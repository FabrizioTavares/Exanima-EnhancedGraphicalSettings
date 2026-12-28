#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include "hearth_sdk.h"
#include "renderer_limits.h"
#include "procedural_sky.h"

#define MOD_ID L"HearthEnhancedGraphics"
#define GAME_VERSION L"EX-00602000-F12F27F3"

enum { CULL_VANILLA = 1, CULL_SIX_PLANES, CULL_DIRECT, CULL_DIRECT_ULTRA };
enum { S_CULL, S_RANGE, S_FADE, S_BLUR, S_ROOM_VEIL, S_SOFT_FOG,
       S_FOG_START, S_FOG_END, S_FOG_RED, S_FOG_GREEN, S_FOG_BLUE, S_MARGIN,
       S_FULL_TEXTURES, S_MAX_ANISO, S_TERRAIN_ENABLED, S_TERRAIN_RADIUS, S_SKY, S_SKY_FOG,
       S_AMBIENT, S_AMBIENT_RED, S_AMBIENT_BLUE, S_AMBIENT_GREEN, S_AMBIENT_STRENGTH, S_COUNT };
enum { TERRAIN_MAX_RADIUS = 100, TERRAIN_MARGIN = 6 };
typedef struct { int radius, high, low, candidates; } TerrainBudget;

typedef struct { float x, y, z; } Vec3;
typedef struct {
    Vec3 normal;
    float distance;
    int32_t lastVertex;
    int32_t padding;
    Vec3 *vertices;
} Plane;

typedef struct {
    void *vmt;
    int32_t lastPlane;
    int32_t padding;
    Plane *planes;
} Frustum;

typedef struct {
    Vec3 center;
    float radius;
    Vec3 extent;
    float padding;
    float basis[9];
} SectorBounds;

_Static_assert(sizeof(Vec3) == 12, "Vec3 layout");
_Static_assert(sizeof(Plane) == 32 && offsetof(Plane, vertices) == 24, "Plane layout");
_Static_assert(offsetof(Frustum, planes) == 16, "Frustum layout");
_Static_assert(offsetof(SectorBounds, basis) == 32 && sizeof(SectorBounds) == 68, "Sector bounds layout");

typedef void (*ViewportFn)(uint8_t *viewport);
typedef int (*DecodeShaderFn)(uint8_t *library, const void *source, int size);
typedef void (*RenderGlobalsFn)(uint8_t *renderer, void *scene);
typedef void (APIENTRY *BindBufferFn)(unsigned target, unsigned buffer);
typedef void (APIENTRY *BufferSubDataFn)(unsigned target, ptrdiff_t offset, ptrdiff_t size, const void *data);
typedef void (*TextureFilterFn)(uint32_t flags);
typedef void (*TextureUploadFn)(uint8_t *texture, void *image);
typedef uint8_t (*SectorTestFn)(Frustum *frustum, const SectorBounds *bounds);
typedef uint8_t (*TerrainUpdateFn)(uint8_t *terrain);
typedef void (*RoomVeilDrawFn)(void *mesh, int part);
typedef void (APIENTRY *TexParameterfFn)(unsigned target, unsigned name, float value);
typedef void (APIENTRY *GetFloatvFn)(unsigned name, float *value);
typedef void (APIENTRY *GetTexParameterfvFn)(unsigned target, unsigned name, float *value);
typedef void (APIENTRY *GetTexLevelParameterivFn)(unsigned target, int level, unsigned name, int *value);
typedef HGLRC (WINAPI *GetCurrentContextFn)(void);
static uint8_t *game;
static HearthLogFn log_line;
static const HearthHooksApiV1 *hooks;
static const HearthPatchApiV1 *patches;
static const HearthNotifyApiV1 *notify;
static const HearthSettingsApiV1 *settings;
static ViewportFn next_frustum;
static ViewportFn refresh_projection;
static DecodeShaderFn next_decode_shader;
static RenderGlobalsFn next_render_globals;
static TextureFilterFn next_asset_anisotropy;
static TextureUploadFn next_queued_texture;
static SectorTestFn next_sector_test;
static TerrainUpdateFn next_terrain_update;
static int active_terrain_radius = -1;
static TerrainBudget terrain_budget;
static volatile LONG64 last_terrain_log;
static SRWLOCK apply_lock = SRWLOCK_INIT;
static volatile LONG mode = CULL_VANILLA;
static volatile LONG range_m = 0;
static volatile LONG reported_six_planes = 0;
static volatile LONG reported_fallback = 0;
static uint32_t frustum_handle;
static uint32_t fog_decode_handle, fog_globals_handle;
static volatile LONG soft_fog = 0;
static volatile LONG fog_far_cm = 0;
static volatile LONG fog_start_m = -1;
static volatile LONG fog_end_m = 0;
static volatile LONG fog_rgb = 0;
static volatile LONG margin_percent = 5;
static volatile LONG full_textures = 0;
static volatile LONG max_anisotropy = 0;
static uint32_t anisotropy_handle, texture_audit_handle;
static uint32_t sector_test_handle;
static volatile LONG auto_room_veil = 0;
static volatile LONG veil_hooks_ready = 0;
static LONG last_veil_hidden = -1;
static volatile LONG reported_room_bounds = 0;
static volatile LONG reported_anisotropy = 0;
static volatile LONG reported_full_textures = 0;
static PVOID volatile fog_viewport;
static volatile LONG fog_shader_mask = 0;
static volatile LONG ambient_template_ready, ambient_fill, reported_ambient;
static volatile LONG reported_fog = 0;

/* FogPos is unused in the stock world shaders in this build. Publish start,
 * end, packed RGB and a marker in its four floats when our fog is active. */
#define FOG_MARKER 10000000.0f
#define AMBIENT_ONLY (-16777218.0f)
#define GL_UNIFORM_BUFFER 0x8A11u
#define GL_TEXTURE_2D 0x0DE1u
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FEu
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FFu
#define GL_TEXTURE_WIDTH 0x1000u
#define GL_TEXTURE_HEIGHT 0x1001u

typedef struct {
    uint32_t rva;
    uint8_t length;
    uint8_t expected[8];
    uint8_t replacement[8];
    uint32_t handle;
} CodePatch;

/* Direct frustum uses the ordinary frustum path for adjacent sectors and
 * normalizes the destination plane count on every visit. */
static CodePatch direct_patches[] = {
    { 0x5B857, 6, {0x0F,0x8D,0x1F,0x01,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}, 0 },
    { 0x5B4A2, 6, {0x0F,0x85,0x75,0x03,0x00,0x00}, {0xE9,0x76,0x03,0x00,0x00,0x90}, 0 },
};

/* Ultra additionally admits render-eligible distant rooms whose native
 * room visibility state is zero. */
static CodePatch ultra_patches[] = {
    { 0x5B440, 2, {0x75,0x3D}, {0xEB,0x3D}, 0 },
};

/* Terrain has its own texture pools and candidate list. These are startup
 * patches: the engine allocates and retains the pools until teardown. */
static CodePatch terrain_patches[] = {
    { 0x1B5542, 4, {0xBD,0x00,0x00,0x00}, {0}, 0 },
    { 0x1B556A, 4, {0x15,0x00,0x00,0x00}, {0}, 0 },
    { 0x1B5574, 4, {0x2B,0x00,0x00,0x00}, {0}, 0 },
    { 0x1B6D59, 4, {0xBD,0x00,0x00,0x00}, {0}, 0 },
    { 0x326E50, 4, {0x20,0x67,0x96,0x4B}, {0}, 0 },
};

/* The mesh update tests obstruction bit 0 at mesh+0x23c. Taking its usual
 * clear/fade-back-to-opaque path also recovers meshes faded before enabling. */
static CodePatch fade_patches[] = {
    { 0x59267, 3, {0x83,0xE0,0x01}, {0x31,0xC0,0x90}, 0 },
};

/* Blur is a vec4 uniform. Its second component is the blur strength read
 * from TPostProcessor+0x78. Preserve the three transition/effect channels. */
static CodePatch blur_patches[] = {
    { 0x202911, 5, {0xF3,0x0F,0x59,0x43,0x78}, {0x0F,0x57,0xC0,0x90,0x90}, 0 },
    { 0x202A2E, 3, {0x8B,0x43,0x78}, {0x31,0xC0,0x90}, 0 },
    { 0x202A53, 3, {0x8B,0x43,0x78}, {0x31,0xC0,0x90}, 0 },
};

/* Both room callbacks draw their generated masks through these four calls.
 * Install once and choose the native draw or skip on the render thread. */
static struct {
    uint32_t rva;
    RoomVeilDrawFn next;
    uint32_t handle;
} veil_calls[] = {
    { 0x144547, NULL, 0 }, { 0x1445C6, NULL, 0 },
    { 0x1445D7, NULL, 0 }, { 0x14476C, NULL, 0 },
};

/* Native texture-detail policy: skip = max(asset priority - detail + 1, 0).
 * Reset only that initial skip. The subsequent maximum texture-size checks,
 * format selection, mip generation, and upload logic remain native. */
static CodePatch texture_resolution_patches[] = {
    { 0x73135, 3, {0x83,0xC1,0x01}, {0x31,0xC9,0x90}, 0 },
    { 0x7384B, 3, {0x83,0xC0,0x01}, {0x31,0xC0,0x90}, 0 },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const HearthSettingV1 defs[S_COUNT] = {
    { sizeof(HearthSettingV1), HEARTH_INT, L"CullingMode", L"Culling mode", NULL,
      L"Six planes adds near/far rejection. Direct frustum bypasses adjacent-room portals. Ultra also tests distant hidden rooms and can increase GPU/CPU load.",
      L"choices:Vanilla|Six planes|Direct frustum|Direct Frustum Ultra", CULL_VANILLA, CULL_VANILLA, CULL_DIRECT_ULTRA, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"CullingDistance", L"Culling distance (m)", NULL,
      L"Maximum forward distance in an enhanced mode. Zero uses the camera's own culling distance.", NULL,
      40, 0, 250, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"DisableObstructionFade", L"Disable obstruction fade", NULL,
      L"Returns camera-obstructing meshes to their normal opacity.", NULL, 0, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"DisablePostProcessBlur", L"Disable post-process blur", NULL,
      L"Sets the engine's Blur strength to zero. Experimental; retains the other post-process channels.", NULL, 0, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"HideRoomVeil", L"Hide room veil", NULL,
      L"Automatically hides room masks in Hearth First Person and restores them in top-down view. Off uses vanilla room masking in every view.", NULL, 1, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"SoftDistanceFog", L"Soft distance fog", NULL,
      L"Blends distant geometry toward the chosen fog color using radial distance from the camera.", NULL, 1, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FogStart", L"Fog start (m)", NULL,
      L"Distance at which the radial fog starts. -1 uses 70 percent of the effective fog end.", L"needs:SoftDistanceFog", -1, -1, 250, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FogEnd", L"Fog end (m)", NULL,
      L"Distance at which the fog becomes opaque. Zero follows the culling distance. Always capped at the effective far plane.", L"needs:SoftDistanceFog", 0, 0, 250, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FogRed", L"Fog color red", NULL,
      L"Red channel, 0 to 255. Black matches the dungeon background.", L"needs:SoftDistanceFog", 0, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FogGreen", L"Fog color green", NULL,
      L"Green channel, 0 to 255.", L"needs:SoftDistanceFog", 0, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FogBlue", L"Fog color blue", NULL,
      L"Blue channel, 0 to 255.", L"needs:SoftDistanceFog", 0, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"FrustumMargin", L"Frustum margin (%)", NULL,
      L"Conservative padding on the four side planes. Zero matches the stock projection; larger values can keep edge geometry visible at some performance cost.", NULL, 5, 0, 30, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"FullTextureResolution", L"Full texture resolution", NULL,
      L"Loads the highest available mip of resource textures, subject to the GPU size limit. May use more VRAM. Restart the game after changing.", NULL, 0, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"MaxAnisotropicFiltering", L"Max anisotropic filtering", NULL,
      L"Uses up to 16x anisotropy on mipmapped, linearly filtered 2D resource textures. Restart the game after changing.", NULL, 0, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"EnhancedTerrainStreaming", L"Enhanced terrain streaming", NULL,
      L"Automatically sizes terrain resource pools and candidate storage. Requires a game restart. Off restores vanilla terrain.", L"section:Terrain", 1, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"TerrainRadius", L"Terrain radius (m)", NULL,
      L"-1 (automatic) uses culling distance plus 6m; 0 uses the stock 44.4m radius with expanded pools. Automatic is capped at 100m. Restart after changes, including culling distance in automatic mode.",
      L"needs:EnhancedTerrainStreaming", -1, -1, TERRAIN_MAX_RADIUS, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"ProceduralSky", L"Procedural sky", NULL,
      L"Draws a procedural sky in native outdoor environments, using the game's sunlight, ambient palette, clouds, wind and rain. Experimental.",
      L"section:Sky", 1, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"MatchOutdoorFog", L"Match outdoor fog to horizon", NULL,
      L"Uses the procedural sky's horizon color for soft distance fog in outdoor environments. Indoor fog and the configured fog distances are preserved.",
      L"needs:ProceduralSky", 1, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_BOOL, L"AmbientLight", L"Ambient Light", NULL,
      L"Adds diffuse fill light indoors. Automatically suspended in native outdoor environments.", L"section:Ambient Light", 0, 0, 1, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"AmbientRed", L"Ambient Red", NULL,
      L"Red component of the indoor fill light.", L"needs:AmbientLight", 255, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"AmbientBlue", L"Ambient Blue", NULL,
      L"Blue component of the indoor fill light.", L"needs:AmbientLight", 255, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"AmbientGreen", L"Ambient Green", NULL,
      L"Green component of the indoor fill light.", L"needs:AmbientLight", 255, 0, 255, 1 },
    { sizeof(HearthSettingV1), HEARTH_INT, L"AmbientStrength", L"Ambient Strength", NULL,
      L"Strength of indoor fill. Zero turns it off and 255 applies full strength.", L"needs:AmbientLight", 10, 0, 255, 1 },
};

static void report(const wchar_t *message, int bad)
{
    wchar_t line[384];
    if (log_line) {
        _snwprintf(line, COUNT(line) - 1, L"[EnhancedGraphics] %ls", message);
        line[COUNT(line) - 1] = 0;
        log_line(line);
    }
    if (bad && notify) notify->Notify(message, HEARTH_NOTE_BAD);
}

static int readable(const void *pointer, size_t length)
{
    MEMORY_BASIC_INFORMATION region;
    uintptr_t start = (uintptr_t)pointer;
    if (!pointer || !VirtualQuery(pointer, &region, sizeof(region))) return 0;
    if (region.State != MEM_COMMIT || (region.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    uintptr_t base = (uintptr_t)region.BaseAddress;
    return start >= base && start - base <= region.RegionSize && length <= region.RegionSize - (start - base);
}

/* First Person exports initialization only. Identify its live camera state
 * using the verified code that reads its active/requested flags and stores
 * the camera pointer. An absent or unrecognized build uses vanilla veils. */
typedef struct {
    const wchar_t *version;
    uint32_t guard_rva;
    uint8_t guard[33];
    uint32_t camera_store_rva;
    uint8_t camera_store[14];
    uint32_t active_rva, requested_rva, camera_rva;
} FirstPersonLayout;

static const FirstPersonLayout first_person_layouts[] = {
    { L"1.3.4", 0xA4D7,
      {0x44,0x8B,0x05,0x92,0x80,0x05,0x00,0x48,0x89,0xCE,0x45,0x85,0xC0,0x0F,0x84,0xDA,0x00,0x00,0x00,
       0x8B,0x05,0x88,0x80,0x05,0x00,0x85,0xC0,0x0F,0x84,0xCC,0x00,0x00,0x00},
      0xE63C, {0x4C,0x89,0x2D,0xFD,0x3E,0x05,0x00,0x48,0x89,0x1D,0xFE,0x3E,0x05,0x00},
      0x62570, 0x62578, 0x62540 },
    { L"1.3.2", 0x4377,
      {0x44,0x8B,0x05,0x32,0x3E,0x05,0x00,0x48,0x89,0xCE,0x45,0x85,0xC0,0x0F,0x84,0xC2,0x00,0x00,0x00,
       0x8B,0x05,0x28,0x3E,0x05,0x00,0x85,0xC0,0x0F,0x84,0xB4,0x00,0x00,0x00},
      0x8659, {0x4C,0x89,0x25,0x20,0xFB,0x04,0x00,0x48,0x89,0x1D,0x21,0xFB,0x04,0x00},
      0x581B0, 0x581B8, 0x58180 },
    { L"1.3.1", 0x4247,
      {0x44,0x8B,0x05,0x62,0x2F,0x05,0x00,0x48,0x89,0xCE,0x45,0x85,0xC0,0x0F,0x84,0xC2,0x00,0x00,0x00,
       0x8B,0x05,0x58,0x2F,0x05,0x00,0x85,0xC0,0x0F,0x84,0xB4,0x00,0x00,0x00},
      0x8369, {0x4C,0x89,0x25,0x10,0xEE,0x04,0x00,0x48,0x89,0x1D,0x11,0xEE,0x04,0x00},
      0x571B0, 0x571B8, 0x57180 },
};

static int module_readable(const uint8_t *module, uint32_t rva, size_t length)
{
    MEMORY_BASIC_INFORMATION region;
    const void *address = module + rva;
    return readable(address, length) && VirtualQuery(address, &region, sizeof(region)) &&
           region.AllocationBase == (const void *)module;
}

static int64_t rip_target(uint32_t instruction_end, const uint8_t *displacement)
{
    int32_t relative;
    memcpy(&relative, displacement, sizeof(relative));
    return (int64_t)instruction_end + relative;
}

/* Newer builds can move code and globals. Require the same two flag reads,
 * shared exit, camera assignment and relative field layout as in 1.3.4. */
static const FirstPersonLayout *scan_first_person_layout(const uint8_t *module)
{
    static FirstPersonLayout match;
    if (!module_readable(module, 0, sizeof(IMAGE_DOS_HEADER))) return NULL;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)module;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        !module_readable(module, (uint32_t)dos->e_lfanew, sizeof(IMAGE_NT_HEADERS64))) return NULL;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(module + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return NULL;
    uint32_t start = nt->OptionalHeader.BaseOfCode, size = nt->OptionalHeader.SizeOfCode;
    uint32_t image_size = nt->OptionalHeader.SizeOfImage;
    if (size < 33 || size > 0x1000000 || start >= image_size || size > image_size-start ||
        !module_readable(module, start, size)) return NULL;

    const FirstPersonLayout *reference = &first_person_layouts[0];
    uint32_t active = 0;
    for (uint32_t rva = start; rva <= start+size-33; ++rva) {
        const uint8_t *code = module + rva;
        if (memcmp(code, reference->guard, 3) || memcmp(code+7, reference->guard+7, 8) ||
            memcmp(code+19, reference->guard+19, 2) || memcmp(code+25, reference->guard+25, 4)) continue;
        int64_t flag = rip_target(rva+7, code+3);
        int64_t exit = rip_target(rva+19, code+15);
        if (flag < 0x30 || flag+12 > image_size || flag % 8 ||
            rip_target(rva+25, code+21) != flag+8 || exit != rip_target(rva+33, code+29) ||
            exit <= rva+33 || exit >= start+size || !module_readable(module, (uint32_t)flag, 12)) continue;
        if (active && active != (uint32_t)flag) return NULL;
        active = (uint32_t)flag;
    }
    if (!active) return NULL;

    uint32_t camera = active-0x30;
    if (!module_readable(module, camera, 16) || (camera >= start && camera < start+size)) return NULL;
    static const uint8_t camera_far_read[] = {0x41,0x8B,0x85,0xD0,0x01,0x00,0x00};
    for (uint32_t rva = start+17; rva <= start+size-14; ++rva) {
        const uint8_t *code = module + rva;
        if (memcmp(code, reference->camera_store, 3) || memcmp(code+7, reference->camera_store+7, 3) ||
            rip_target(rva+7, code+3) != camera || rip_target(rva+14, code+10) != camera+8 ||
            memcmp(code-17, camera_far_read, sizeof(camera_far_read))) continue;
        match = (FirstPersonLayout){.version = L"(compatible camera layout)", .active_rva = active,
                                   .requested_rva = active+8, .camera_rva = camera};
        return &match;
    }
    return NULL;
}

static const FirstPersonLayout *find_first_person_layout(const uint8_t *module)
{
    for (size_t i = 0; i < COUNT(first_person_layouts); ++i) {
        const FirstPersonLayout *layout = &first_person_layouts[i];
        if (module_readable(module, layout->guard_rva, sizeof(layout->guard)) &&
            module_readable(module, layout->camera_store_rva, sizeof(layout->camera_store)) &&
            module_readable(module, layout->active_rva, sizeof(LONG)) &&
            module_readable(module, layout->requested_rva, sizeof(LONG)) &&
            module_readable(module, layout->camera_rva, sizeof(void *)) &&
            memcmp(module + layout->guard_rva, layout->guard, sizeof(layout->guard)) == 0 &&
            memcmp(module + layout->camera_store_rva, layout->camera_store, sizeof(layout->camera_store)) == 0)
            return layout;
    }
    return scan_first_person_layout(module);
}

static int first_person_owns_camera(const uint8_t *module, const FirstPersonLayout *layout,
                                   const void *camera)
{
    if (!layout || !camera) return 0;
    return *(const volatile LONG *)(module + layout->active_rva) == 1 &&
           *(const volatile LONG *)(module + layout->requested_rva) == 1 &&
           *(void *const volatile *)(module + layout->camera_rva) == camera;
}

static int is_first_person_view(void)
{
    static HMODULE detected_module;
    static const FirstPersonLayout *layout;
    HMODULE module = GetModuleHandleW(L"HearthFirstPerson.dll");
    if (module != detected_module) {
        detected_module = module;
        layout = module ? find_first_person_layout((const uint8_t *)module) : NULL;
        if (layout) {
            wchar_t line[100];
            _snwprintf(line, COUNT(line), L"Automatic room veil: First Person %ls detected.", layout->version);
            report(line, 0);
        } else if (module) {
            report(L"Automatic room veil: unrecognized First Person build; using vanilla room masks.", 0);
        }
    }

    if (!module || !layout) return 0;
    const uint8_t *viewport = *(uint8_t *const *)(game + 0x49C9E0);
    return readable(viewport, 0x58) &&
           first_person_owns_camera((const uint8_t *)module, layout, *(void *const *)(viewport + 0x50));
}

static void draw_room_veil(size_t site, void *mesh, int part)
{
    LONG hidden = InterlockedCompareExchange(&veil_hooks_ready, 0, 0) &&
                  InterlockedCompareExchange(&auto_room_veil, 0, 0) && is_first_person_view();
    if (hidden != last_veil_hidden) {
        last_veil_hidden = hidden;
        report(hidden ? L"Room veil: first-person masks hidden." : L"Room veil: vanilla masks active.", 0);
    }
    if (!hidden) veil_calls[site].next(mesh, part);
}

static void room_veil_draw_0(void *mesh, int part) { draw_room_veil(0, mesh, part); }
static void room_veil_draw_1(void *mesh, int part) { draw_room_veil(1, mesh, part); }
static void room_veil_draw_2(void *mesh, int part) { draw_room_veil(2, mesh, part); }
static void room_veil_draw_3(void *mesh, int part) { draw_room_veil(3, mesh, part); }

static void remove_room_veil_hooks(void)
{
    InterlockedExchange(&veil_hooks_ready, 0);
    for (size_t i = COUNT(veil_calls); i > 0; --i) {
        if (veil_calls[i - 1].handle && hooks->Remove(MOD_ID, veil_calls[i - 1].handle) == 0)
            veil_calls[i - 1].handle = 0;
    }
}

static void install_room_veil_hooks(const HearthCallHookApiV1 *calls)
{
    static const RoomVeilDrawFn replacements[] = {
        room_veil_draw_0, room_veil_draw_1, room_veil_draw_2, room_veil_draw_3
    };
    for (size_t i = 0; i < COUNT(veil_calls); ++i) {
        HearthHookResult result = {.size = sizeof(result)};
        int status = calls->Install(MOD_ID, game + veil_calls[i].rva, game + 0x4CFF0,
                                    (void *)replacements[i], (void **)&veil_calls[i].next, &result);
        veil_calls[i].handle = result.handle;
        if (status != 0 || !result.handle || !veil_calls[i].next || (result.flags & (8 | 16))) {
            remove_room_veil_hooks();
            report(L"Could not install all automatic room veil hooks; using vanilla masks.", 1);
            return;
        }
    }
    InterlockedExchange(&veil_hooks_ready, 1);
}

/* The stock TTexture setup calls this after binding the resource texture
 * and setting its min/mag filters. Other call sites for render targets are
 * untouched. Preserve the native filtering for non-mipmapped assets and
 * materials that deliberately use nearest sampling. */
static void asset_anisotropy(uint32_t flags)
{
    next_asset_anisotropy(flags);
    if (!InterlockedCompareExchange(&max_anisotropy, 0, 0) ||
        (flags & 0x50u) != 0x50u || *(uint8_t *)(game + 0x2ABD50) == 0 ||
        *(int *)(game + 0x49B5F0) != 0 || *(unsigned *)(game + 0x49B608) != GL_TEXTURE_2D) return;

    HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    if (!gl) return;
    GetCurrentContextFn current_context = (GetCurrentContextFn)(void *)GetProcAddress(gl, "wglGetCurrentContext");
    GetFloatvFn get_float = (GetFloatvFn)(void *)GetProcAddress(gl, "glGetFloatv");
    TexParameterfFn set_parameter = *(TexParameterfFn *)(game + 0x4986C0);
    if (!current_context || !get_float || !set_parameter) return;

    static HGLRC last_context;
    static float maximum;
    HGLRC context = current_context();
    if (!context) return;
    if (context != last_context) {
        last_context = context;
        maximum = 1.0f;
        get_float(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
        if (!isfinite(maximum) || maximum < 1.0f) maximum = 1.0f;
        if (maximum > 16.0f) maximum = 16.0f;
    }
    set_parameter(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, maximum);
    if (InterlockedCompareExchange(&reported_anisotropy, 1, 0) == 0) {
        GetTexParameterfvFn get_parameter = (GetTexParameterfvFn)(void *)GetProcAddress(gl, "glGetTexParameterfv");
        float applied = 0.0f;
        if (get_parameter) get_parameter(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, &applied);
        wchar_t line[120];
        _snwprintf(line, COUNT(line), L"Texture anisotropy: requested %.1fx, GPU reports %.1fx.", (double)maximum, (double)applied);
        report(line, 0);
    }
}

/* Audit the upload queue for assets whose priority normally discards a mip.
 * The binding is still validated before querying its actual level 0 size. */
static void queued_texture(uint8_t *texture, void *image)
{
    next_queued_texture(texture, image);
    if (!InterlockedCompareExchange(&full_textures, 0, 0) || !readable(texture, 0x60) ||
        *(int *)(game + 0x49B5F0) != 0 || *(void **)(game + 0x49B600) != texture ||
        *(unsigned *)(game + 0x49B608) != GL_TEXTURE_2D) return;
    unsigned priority = (*(uint32_t *)(texture + 0x18) >> 22) & 3u;
    int native_skip = (int)priority - *(int *)(game + 0x2AC040) + 1;
    if (native_skip <= 0 || InterlockedCompareExchange(&reported_full_textures, 0, 0) >= 24) return;

    HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    if (!gl) return;
    GetTexLevelParameterivFn query = (GetTexLevelParameterivFn)(void *)GetProcAddress(gl, "glGetTexLevelParameteriv");
    if (!query) return;
    int width = 0, height = 0;
    query(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    query(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
    if (width <= 0 || height <= 0) return;

    unsigned source_width = *(uint16_t *)(texture + 0x28);
    unsigned source_height = *(uint16_t *)(texture + 0x2A);
    char name[17] = {0};
    memcpy(name, texture + 8, 16);
    for (int i = 0; i < 16 && name[i]; ++i) {
        if ((unsigned char)name[i] < 32 || (unsigned char)name[i] > 126) name[i] = '?';
    }
    if (InterlockedIncrement(&reported_full_textures) > 24) return;
    wchar_t line[180];
    _snwprintf(line, COUNT(line), L"Full texture %hs: source %ux%u, GPU level 0 %dx%d, native skip %d.",
               name, source_width, source_height, width, height, native_skip);
    report(line, 0);
}

typedef struct { size_t length; uint32_t hash; } ShaderSignature;

/* The eight stock world fragment templates, after native decoding. */
static const ShaderSignature fog_shaders[] = {
    { 2711, 0xC50B3E57 }, { 5355, 0x72A58BA6 },
    { 6611, 0x2FF5C9BC }, { 979,  0x5155C999 },
    { 5307, 0x2CF2E43A }, { 7998, 0xB2C340B1 },
    { 4510, 0x34B567E9 }, { 3057, 0x08AC885E },
};

/* Multiply-blended materials converge to white, their neutral color.
 * The same world-space distance convention as the engine's original fog
 * makes the distance transition radial instead of planar. */
static const char fog_glsl[] =
    "\nif (FogPos.w == 10000001.0 || (FogPos.w <= -8388608.0 && FogPos.z >= 0.0)) {\n"
    "  float hearthFog = smoothstep(FogPos.x, FogPos.y, distance(vrPos.xyz, ViewPos.xyz));\n"
    "{?Shd.BlendMode = 4?}\n"
    "  FragColor.rgb = mix(FragColor.rgb, vec3(1.0), hearthFog);\n"
    "{?ELSE?}\n"
    "  uint hearthRGB = uint(FogPos.z);\n"
    "  vec3 hearthColor = vec3(float((hearthRGB >> 16u) & 255u), float((hearthRGB >> 8u) & 255u), float(hearthRGB & 255u)) / 255.0;\n"
    "  FragColor.rgb = mix(FragColor.rgb, hearthColor, hearthFog);\n"
    "{?END?}\n"
    "}\n";

/* The native ambient term is multiplied by material diffuse colour later.
 * Inject fill here so it also reaches fragments with no existing GI. */
static const char ambient_glsl[] =
    "\n{?Env.Outdoor?}\n{?ELSE?}\n"
    "if (FogPos.w <= -8388608.0 && FogPos.w >= -33554430.0) {\n"
    "  uint encodedAmbient = uint(-FogPos.w);\n"
    "  uint hearthAmbient = encodedAmbient < 16777216u ? encodedAmbient - 8388608u : 8388608u + (encodedAmbient - 16777216u)/2u;\n"
    "  amb += vec3(float((hearthAmbient >> 16u) & 255u), float((hearthAmbient >> 8u) & 255u), float(hearthAmbient & 255u)) / 255.0;\n"
    "}\n{?END?}\n";

static uint32_t shader_hash(const char *source, size_t length)
{
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; ++i) {
        hash ^= (uint8_t)source[i];
        hash *= 16777619u;
    }
    return hash;
}

/* The engine decodes each template into its shader library scratch buffer,
 * with the returned byte count including NUL. Extend only byte-identical
 * fragment templates at their final main() brace. The engine's ordinary
 * preprocessor then compiles the remaining template syntax as usual. */
static int decode_shader(uint8_t *library, const void *source, int size)
{
    int decoded = next_decode_shader(library, source, size);
    if (decoded <= 1 || !readable(library, 0x80A0)) return decoded;
    char *code = *(char **)(library + 0x8098);
    size_t length = (size_t)decoded - 1;
    size_t reserve = sizeof(fog_glsl) > sizeof(ambient_glsl) ? sizeof(fog_glsl) : sizeof(ambient_glsl);
    if ((uintptr_t)code < (uintptr_t)library + 0x30 ||
        (uintptr_t)code > (uintptr_t)library + 0x8030 ||
        length + reserve + 8192 > (uintptr_t)library + 0x8030 - (uintptr_t)code ||
        !readable(code, length + reserve) || code[length] != '\0') return decoded;

    uint32_t hash = shader_hash(code, length);
    if (length == 2078 && hash == UINT32_C(0x25A04ADE)) {
        memcpy(code + length, ambient_glsl, sizeof(ambient_glsl));
        if (InterlockedExchange(&ambient_template_ready, 1) == 0)
            report(L"Indoor ambient shader template prepared.", 0);
        return decoded + (int)sizeof(ambient_glsl) - 1;
    }

    for (size_t i = 0; i < COUNT(fog_shaders); ++i) {
        if (fog_shaders[i].length != length || fog_shaders[i].hash != hash) continue;
        char *last_brace = strrchr(code, '}');
        if (!last_brace || last_brace <= code || last_brace >= code + length) return decoded;
        size_t extra = sizeof(fog_glsl) - 1;
        memmove(last_brace + extra, last_brace, (size_t)(code + length - last_brace) + 1);
        memcpy(last_brace, fog_glsl, extra);
        LONG bit = 1L << i;
        if (!(InterlockedOr(&fog_shader_mask, bit) & bit)) {
            wchar_t line[100];
            _snwprintf(line, COUNT(line), L"Soft fog shader template %u prepared.", (unsigned)(i + 1));
            report(line, 0);
        }
        return decoded + (int)extra;
    }
    return decoded;
}

/* The native global upload has returned and rebound the material UBO.
 * Publish the range in the global UBO, then restore that binding. Only
 * the main perspective viewport whose frustum was just extended qualifies. */
static void fog_parameters(float result[4], LONG far_cm, LONG start_m, LONG end_m, LONG rgb)
{
    float end = (float)far_cm;
    if (end_m > 0 && (float)end_m * 100.0f < end) end = (float)end_m * 100.0f;
    float start = start_m < 0 ? end * 0.7f : (float)start_m * 100.0f;
    if (start >= end) start = fmaxf(0.0f, end - 100.0f);
    result[0] = start;
    result[1] = end;
    result[2] = (float)rgb;
    result[3] = FOG_MARKER + 1.0f;
}

static void render_globals(uint8_t *renderer, void *scene)
{
    next_render_globals(renderer, scene);
    uint8_t *viewport = *(uint8_t **)(game + 0x49C9E0);
    LONG far_cm = InterlockedCompareExchange(&fog_far_cm, 0, 0);
    int fog = InterlockedCompareExchange(&soft_fog, 0, 0) &&
              InterlockedCompareExchange(&mode, 0, 0) != CULL_VANILLA && far_cm > 0 &&
              InterlockedCompareExchange(&fog_shader_mask, 0, 0) && viewport &&
              viewport == InterlockedCompareExchangePointer(&fog_viewport, NULL, NULL);
    LONG fill = InterlockedCompareExchange(&ambient_fill, 0, 0);
    if (fill && InterlockedCompareExchange(&ambient_template_ready, 0, 0) &&
        viewport == *(uint8_t **)(game + 0x4F0BF0) && readable(viewport, 0x140) &&
        *(void **)(viewport + 0x138) == scene && readable(scene, 0x120)) {
        const uint8_t *environment = *(uint8_t **)((uint8_t *)scene + 0x118);
        if (!readable(environment, 0x32A) || environment[0x329]) fill = 0;
    } else fill = 0;
    if ((!fog && !fill) || !readable(renderer, 0x544)) return;

    unsigned global_buffer = *(unsigned *)(renderer + 0x440);
    unsigned material_buffer = *(unsigned *)(renderer + 0x540);
    BindBufferFn bind = *(BindBufferFn *)(game + 0x498BB0);
    BufferSubDataFn update = *(BufferSubDataFn *)(game + 0x498C00);
    if (!global_buffer || !material_buffer || !bind || !update) return;
    float values[4] = {0.0f, 0.0f, AMBIENT_ONLY, 0.0f};
    if (fog) {
        LONG rgb = InterlockedCompareExchange(&fog_rgb, 0, 0);
        (void)outdoor_fog_rgb(scene, viewport, &rgb);
        fog_parameters(values, far_cm, InterlockedCompareExchange(&fog_start_m, 0, 0),
                       InterlockedCompareExchange(&fog_end_m, 0, 0), rgb);
    }
    /* Encode all 24 RGB bits as exact finite floats, compatible with GLSL 150. */
    if (fill) values[3] = fill < 8388608 ? -(float)(8388608 + fill) : -(float)(16777216 + 2*(fill-8388608));
    bind(GL_UNIFORM_BUFFER, global_buffer);
    update(GL_UNIFORM_BUFFER, 0xE0, sizeof(values), values);
    bind(GL_UNIFORM_BUFFER, material_buffer);
    if (fog && InterlockedCompareExchange(&reported_fog, 1, 0) == 0)
        report(L"Radial fog parameters uploaded to the world shaders.", 0);
    if (fill && InterlockedCompareExchange(&reported_ambient, 1, 0) == 0)
        report(L"Indoor ambient fill uploaded to the world shaders.", 0);
}

static Vec3 add(Vec3 a, Vec3 b) { return (Vec3){ a.x+b.x, a.y+b.y, a.z+b.z }; }
static Vec3 subtract(Vec3 a, Vec3 b) { return (Vec3){ a.x-b.x, a.y-b.y, a.z-b.z }; }
static Vec3 scale(Vec3 a, float s) { return (Vec3){ a.x*s, a.y*s, a.z*s }; }
static float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static Vec3 cross(Vec3 a, Vec3 b)
{
    return (Vec3){ a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x };
}

/* Dungeon room sectors represent a horizontal grid. The engine gives each
 * one the same nominal height (0..280cm), regardless of the mesh elevation.
 * If a perspective viewpoint is outside that height, keep the room's X/Z
 * bounds and conservatively extend its Y interval to the frustum's corners. */
static int extend_room_bounds(const Frustum *frustum, const SectorBounds *bounds, SectorBounds *expanded)
{
    if (!readable(frustum, sizeof(*frustum)) || frustum->lastPlane != 5 ||
        !readable(frustum->planes, 6 * sizeof(Plane))) return 0;
    const Plane *planes = frustum->planes;
    if (planes[4].lastVertex != 3 || planes[5].lastVertex != 3 ||
        !readable(planes[4].vertices, 4 * sizeof(Vec3)) ||
        !readable(planes[5].vertices, 4 * sizeof(Vec3))) return 0;

    static const float identity[9] = {1,0,0,0,1,0,0,0,1};
    if (!isfinite(bounds->center.x) || !isfinite(bounds->center.z) ||
        !isfinite(bounds->extent.x) || !isfinite(bounds->extent.z) ||
        bounds->extent.x <= 0.0f || bounds->extent.z <= 0.0f ||
        bounds->center.y != 140.0f || bounds->extent.y != 140.0f ||
        memcmp(bounds->basis, identity, sizeof(identity)) != 0) return 0;

    Vec3 low = {INFINITY, INFINITY, INFINITY};
    Vec3 high = {-INFINITY, -INFINITY, -INFINITY};
    float near_y = 0.0f;
    for (int face = 4; face <= 5; ++face) {
        for (int corner = 0; corner < 4; ++corner) {
            Vec3 v = planes[face].vertices[corner];
            if (!isfinite(v.x) || !isfinite(v.y) || !isfinite(v.z) || fabsf(v.y) > 10000000.0f) return 0;
            low.x = fminf(low.x, v.x); low.y = fminf(low.y, v.y); low.z = fminf(low.z, v.z);
            high.x = fmaxf(high.x, v.x); high.y = fmaxf(high.y, v.y); high.z = fmaxf(high.z, v.z);
            if (face == 4) near_y += v.y * 0.25f;
        }
    }
    if (near_y >= 0.0f && near_y <= 280.0f) return 0;
    if (high.x < bounds->center.x - bounds->extent.x || low.x > bounds->center.x + bounds->extent.x ||
        high.z < bounds->center.z - bounds->extent.z || low.z > bounds->center.z + bounds->extent.z) return 0;

    low.y = fminf(0.0f, low.y);
    high.y = fmaxf(280.0f, high.y);
    *expanded = *bounds;
    expanded->center.y = (low.y + high.y) * 0.5f;
    expanded->extent.y = (high.y - low.y) * 0.5f;
    expanded->radius = sqrtf(dot(expanded->extent, expanded->extent));
    return isfinite(expanded->radius);
}

/* Hook only the coarse scene-sector test. Per-object frustum tests use
 * their original bounds and the same six planes. The room's stored bounds,
 * collision data and visibility state are never modified. */
static uint8_t sector_visibility(Frustum *frustum, const SectorBounds *bounds)
{
    uint8_t visible = next_sector_test(frustum, bounds);
    if (visible || InterlockedCompareExchange(&mode, 0, 0) == CULL_VANILLA ||
        !readable(bounds, sizeof(*bounds))) return visible;

    const uint8_t *sector = (const uint8_t *)bounds - 0x20;
    if (!readable(sector, 0x378) || *(void *const *)sector != game + 0x2FC968 ||
        *(void *const *)(sector + 0x370) != game + 0x142AC0) return visible;

    SectorBounds expanded;
    if (!extend_room_bounds(frustum, bounds, &expanded)) return visible;
    visible = next_sector_test(frustum, &expanded);
    if (visible && InterlockedCompareExchange(&reported_room_bounds, 1, 0) == 0)
        report(L"Recovered a dungeon sector rejected by its nominal vertical bounds.", 0);
    return visible;
}

static int make_plane(Vec3 vertices[4], Vec3 inside, Plane *plane)
{
    Vec3 normal = cross(subtract(vertices[1], vertices[0]), subtract(vertices[2], vertices[0]));
    float length = sqrtf(dot(normal, normal));
    if (!isfinite(length) || length < 1e-8f) return 0;
    normal = scale(normal, 1.0f / length);
    float distance = -dot(normal, vertices[0]);
    float sign = dot(normal, inside) + distance;
    if (!isfinite(sign) || fabsf(sign) < 1e-5f) return 0;
    if (sign > 0.0f) {
        normal = scale(normal, -1.0f);
        distance = -distance;
        Vec3 temp = vertices[1];
        vertices[1] = vertices[3];
        vertices[3] = temp;
    }
    plane->normal = normal;
    plane->distance = distance;
    return 1;
}

static Vec3 polygon_center(const Vec3 vertices[4])
{
    Vec3 center = {0, 0, 0};
    for (int i = 0; i < 4; ++i) center = add(center, vertices[i]);
    return scale(center, 0.25f);
}

/* The stock builder publishes four sides of a truncated pyramid. Derive
 * all six faces from the same eight corners so the far cap and side face
 * vertices agree. Widen the culling volume about its axis, leaving the
 * renderer's projection and displayed FOV untouched. */
static int append_end_planes(uint8_t *viewport, Vec3 camera_position, float near_z, float far_z,
                             LONG max_m, LONG margin, float *effective_far)
{
    Frustum *root = *(Frustum **)(viewport + 0x140);
    if (!readable(root, sizeof(*root)) || root->lastPlane != 3 ||
        !readable(root->planes, 6 * sizeof(Plane))) return 0;

    Plane *p = root->planes;
    for (int i = 0; i < 6; ++i) {
        if (p[i].lastVertex != 3 || !readable(p[i].vertices, 4 * sizeof(Vec3))) return 0;
    }

    Vec3 original[8] = { p[0].vertices[1], p[0].vertices[0], p[3].vertices[0], p[3].vertices[1],
                         p[0].vertices[2], p[0].vertices[3], p[3].vertices[3], p[3].vertices[2] };
    /* The two opposite stock faces can start at opposite corners. Ensure
     * both end polygons are cyclic, with each far corner paired to its near
     * counterpart. Otherwise the end faces can have crossed edges. */
    Vec3 first_edge = subtract(original[2], original[1]);
    Vec3 second_edge = subtract(original[3], original[1]);
    if (dot(first_edge, first_edge) > dot(second_edge, second_edge)) {
        Vec3 swap = original[2];
        original[2] = original[3];
        original[3] = swap;
        swap = original[6];
        original[6] = original[7];
        original[7] = swap;
    }
    Vec3 near_vertices[4], far_vertices[4];
    memcpy(near_vertices, original, sizeof(near_vertices));
    memcpy(far_vertices, original + 4, sizeof(far_vertices));
    Vec3 near_center = polygon_center(near_vertices);
    Vec3 far_center = polygon_center(far_vertices);
    Vec3 axis = subtract(far_center, near_center);
    float axis_length = sqrtf(dot(axis, axis));
    if (!isfinite(axis_length) || axis_length <= 0.0f) return 0;
    axis = scale(axis, 1.0f / axis_length);

    /* Camera-space distances measured from the actual constructed geometry
     * account for the projection's depth conversion and world transform. */
    float actual_near = dot(subtract(near_center, camera_position), axis);
    float actual_far = dot(subtract(far_center, camera_position), axis);
    if (!isfinite(actual_near) || !isfinite(actual_far) || actual_near <= 0.0f || actual_far <= actual_near ||
        fabsf(actual_near - near_z) > fmaxf(near_z * 0.1f, 1.0f) ||
        fabsf(actual_far - far_z) > fmaxf(far_z * 0.1f, 1.0f)) return 0;

    float horizontal_slope = sqrtf(dot(subtract(near_vertices[1], near_vertices[0]),
                                       subtract(near_vertices[1], near_vertices[0]))) * 0.5f / actual_near;
    float vertical_slope = sqrtf(dot(subtract(near_vertices[3], near_vertices[0]),
                                     subtract(near_vertices[3], near_vertices[0]))) * 0.5f / actual_near;
    float padding = 1.0f + (float)margin * 0.01f;
    for (int i = 0; i < 4; ++i) {
        near_vertices[i] = add(near_center, scale(subtract(near_vertices[i], near_center), padding));
        far_vertices[i] = add(far_center, scale(subtract(far_vertices[i], far_center), padding));
    }
    float cap = (float)max_m * 100.0f;
    float final_far = actual_far;
    if (max_m > 0 && cap > actual_near && cap < actual_far) {
        float t = (cap - actual_near) / (actual_far - actual_near);
        for (int i = 0; i < 4; ++i)
            far_vertices[i] = add(near_vertices[i], scale(subtract(far_vertices[i], near_vertices[i]), t));
        final_far = cap;
    }

    Vec3 center = {0, 0, 0};
    for (int i = 0; i < 4; ++i) center = add(center, add(near_vertices[i], far_vertices[i]));
    center = scale(center, 0.125f);
    for (int i = 0; i < 4; ++i) {
        float side = dot(p[i].normal, center) + p[i].distance;
        if (!isfinite(side) || side > 0.25f) return 0;
    }

    Plane proposed[6];
    Vec3 faces[6][4];
    memcpy(proposed, p, sizeof(proposed));
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            int corner = 0;
            for (; corner < 8; ++corner) {
                Vec3 delta = subtract(p[i].vertices[j], original[corner]);
                if (dot(delta, delta) < 0.001f) break;
            }
            if (corner == 8) return 0;
            faces[i][j] = corner < 4 ? near_vertices[corner] : far_vertices[corner - 4];
        }
        if (!make_plane(faces[i], center, &proposed[i]) || dot(proposed[i].normal, p[i].normal) < 0.9f) return 0;
    }
    memcpy(faces[4], near_vertices, sizeof(near_vertices));
    memcpy(faces[5], far_vertices, sizeof(far_vertices));
    if (!make_plane(faces[4], center, &proposed[4]) || !make_plane(faces[5], center, &proposed[5])) return 0;
    for (int i = 0; i < 6; ++i) {
        memcpy(proposed[i].vertices, faces[i], sizeof(faces[i]));
        p[i] = proposed[i];
    }
    root->lastPlane = 5;
    *effective_far = final_far;

    /* Compare the unpadded native geometry with the projection scales.
     * Log changes in slope, including changes from First Person's FOV. */
    static float last_h = 0.0f, last_v = 0.0f;
    if (fabsf(horizontal_slope - last_h) > 0.02f || fabsf(vertical_slope - last_v) > 0.02f) {
        last_h = horizontal_slope;
        last_v = vertical_slope;
        float x_scale = fabsf(*(float *)(viewport + 0xA0));
        float y_scale = fabsf(*(float *)(viewport + 0xB4));
        if (x_scale > 0.0f && y_scale > 0.0f) {
            wchar_t line[150];
            _snwprintf(line, COUNT(line), L"Native frustum slopes %.3f / %.3f; projection slopes %.3f / %.3f (before padding).",
                       (double)horizontal_slope, (double)vertical_slope, (double)(1.0f / x_scale), (double)(1.0f / y_scale));
            report(line, 0);
        }
    }
    return 1;
}

static void viewport_frustum(uint8_t *viewport)
{
    InterlockedExchange(&fog_far_cm, 0);
    InterlockedExchangePointer(&fog_viewport, NULL);
    LONG current_mode = InterlockedCompareExchange(&mode, 0, 0);
    LONG max_m = InterlockedCompareExchange(&range_m, 0, 0);
    if (current_mode == CULL_VANILLA || !readable(viewport, 0x148)) {
        next_frustum(viewport);
        return;
    }

    uint8_t *camera = *(uint8_t **)(viewport + 0x50);
    if (!readable(camera, 0x1D4) || *(void **)camera != game + 0x2FCD08) {
        next_frustum(viewport);
        return;
    }
    float fov = *(float *)(camera + 0x1C8);
    float near_z = *(float *)(camera + 0x1CC);
    float camera_far = *(float *)(camera + 0x1D0);
    if (!isfinite(fov) || !isfinite(near_z) || !isfinite(camera_far) ||
        fov <= 0.0f || near_z <= 0.0f || (camera_far > 0.0f && camera_far <= near_z)) {
        next_frustum(viewport);
        return;
    }

    /* First Person changes camera fields at its navigation update. Refresh
     * the projection at the native frustum construction, after that update. */
    refresh_projection(viewport);
    next_frustum(viewport);
    float far_z = *(float *)(viewport + 0x120);
    if (!isfinite(far_z) || far_z <= near_z) return;
    float effective_far;
    Vec3 camera_position;
    memcpy(&camera_position, camera + 0x64, sizeof(camera_position));
    LONG margin = InterlockedCompareExchange(&margin_percent, 0, 0);
    if (append_end_planes(viewport, camera_position, near_z, far_z, max_m, margin, &effective_far)) {
        if (effective_far <= 1000000.0f) {
            InterlockedExchangePointer(&fog_viewport, viewport);
            InterlockedExchange(&fog_far_cm, (LONG)effective_far);
        }
        if (InterlockedCompareExchange(&reported_six_planes, 1, 0) == 0)
            report(L"Six-plane viewport frustum constructed successfully.", 0);
    } else if (InterlockedCompareExchange(&reported_fallback, 1, 0) == 0) {
        report(L"Viewport frustum layout or geometry did not validate; keeping its stock planes.", 0);
    }
}

static int remove_group(CodePatch *group, size_t count)
{
    int success = 1;
    for (size_t i = count; i > 0; --i) {
        CodePatch *p = &group[i-1];
        if (p->handle && hooks->Remove(MOD_ID, p->handle) == 0) p->handle = 0;
        else if (p->handle) success = 0;
    }
    return success;
}

static int set_group(CodePatch *group, size_t count, int enabled)
{
    if (!enabled) return remove_group(group, count);
    for (size_t i = 0; i < count; ++i) {
        CodePatch *p = &group[i];
        if (p->handle) continue;
        HearthHookResult result = { .size = sizeof(result) };
        int status = patches->Patch(MOD_ID, game + p->rva, p->expected, p->length,
                                    0, p->replacement, p->length, &result);
        if (status != 0 || !result.handle || result.flags & (8 | 16)) {
            if (result.handle) p->handle = result.handle;
            (void)remove_group(group, count);
            wchar_t failure[160];
            _snwprintf(failure, COUNT(failure) - 1, L"Patch +%08X failed (%d, flags %u).", p->rva, status, result.flags);
            failure[COUNT(failure) - 1] = 0;
            report(failure, 1);
            return 0;
        }
        p->handle = result.handle;
    }
    return 1;
}

static int active_signature(uint32_t rva, const uint8_t *expected, size_t length)
{
    return readable(game + rva, length) && memcmp(game + rva, expected, length) == 0;
}

static LONG setting_integer(double value, LONG minimum, LONG maximum, LONG fallback)
{
    if (!isfinite(value) || value < (double)minimum || value > (double)maximum) return fallback;
    return (LONG)value;
}

/* Observe the native terrain update after it has allocated/recycled tiles.
 * The main-view bit and the terrain-only draw rejection bit are independent. */
static uint8_t terrain_update(uint8_t *terrain)
{
    uint8_t result = next_terrain_update(terrain);
    LONG64 now = (LONG64)GetTickCount64();
    LONG64 previous = InterlockedCompareExchange64(&last_terrain_log, 0, 0);
    if (previous && now - previous < 10000) return result;
    if (!readable(terrain, 0x1C8) || *(int32_t *)(terrain + 0x188) == 0) return result;
    if (InterlockedCompareExchange64(&last_terrain_log, now, previous) != previous) return result;

    int32_t count = *(int32_t *)(terrain + 0x1B8);
    int32_t capacity = terrain_budget.candidates;
    uint8_t **tiles = *(uint8_t ***)(terrain + 0x1C0);
    if (count < 0 || count > capacity || (count && !readable(tiles, (size_t)count * sizeof(*tiles)))) {
        report(L"Terrain diagnostics: unexpected candidate list layout.", 0);
        return result;
    }
    int visible = 0, rejected = 0;
    for (int32_t i = 0; i < count; ++i) {
        if (!readable(tiles[i], 0x444)) continue;
        if (*(uint32_t *)(tiles[i] + 0xE0) & 1) {
            ++visible;
            if (*(uint32_t *)(tiles[i] + 0x440) & 4) ++rejected;
        }
    }
    wchar_t line[220];
    _snwprintf(line, COUNT(line), L"Terrain: pool=%d, free high=%d, free low=%d, candidates=%d/%d, main-view=%d, main-view without drawable tile=%d.",
               *(int32_t *)(terrain + 0x188), *(int32_t *)(terrain + 0x1A8),
               *(int32_t *)(terrain + 0x198), count, capacity, visible, rejected);
    report(line, 0);
    return result;
}

static int requested_terrain_radius(const double *values)
{
    if (values[S_TERRAIN_ENABLED] < 0.5) return -2;
    LONG radius = setting_integer(values[S_TERRAIN_RADIUS], -1, TERRAIN_MAX_RADIUS, -1);
    if (radius >= 0) return (int)radius;
    LONG culling = setting_integer(values[S_RANGE], 0, 250, 40);
    if (!culling) culling = 40;
    radius = culling + TERRAIN_MARGIN;
    return radius > TERRAIN_MAX_RADIUS ? TERRAIN_MAX_RADIUS : (int)radius;
}

/* The cells centered inside a circle are contained in a circle expanded by
 * half a cell diagonal. This bounds the count even with an offset grid. */
static int terrain_tile_bound(double radius)
{
    double expanded = radius + 6.0 / sqrt(2.0);
    return (int)ceil(3.141592653589793 * expanded * expanded / 36.0) + 4;
}

static TerrainBudget calculate_terrain_budget(int radius)
{
    double distance = radius == 0 ? 44.4 : (double)radius;
    TerrainBudget budget = { radius, terrain_tile_bound(fmin(15.0, distance)),
                             terrain_tile_bound(distance), 0 };
    budget.candidates = budget.high + budget.low;
    return budget;
}

static void initialize_terrain(int requested, const HearthCallHookApiV1 *calls)
{
    active_terrain_radius = -2;
    if (requested < 0) return;

    static const uint8_t candidate_allocation[] = {0x48,0xC7,0x44,0x24,0x20,0xBD,0,0,0};
    static const uint8_t high_pool[] = {0xC7,0x83,0xA8,0x01,0,0,0x15,0,0,0};
    static const uint8_t low_pool[] = {0xC7,0x83,0x98,0x01,0,0,0x2B,0,0,0};
    static const uint8_t candidate_limit[] = {0x81,0xBA,0xB8,0x01,0,0,0xBD,0,0,0};
    static const uint8_t radius[] = {0x20,0x67,0x96,0x4B};
    if (!active_signature(0x1B553D, candidate_allocation, sizeof(candidate_allocation)) ||
        !active_signature(0x1B5564, high_pool, sizeof(high_pool)) ||
        !active_signature(0x1B556E, low_pool, sizeof(low_pool)) ||
        !active_signature(0x1B6D53, candidate_limit, sizeof(candidate_limit)) ||
        !active_signature(0x326E50, radius, sizeof(radius))) {
        report(L"Terrain streaming signatures unavailable. Using vanilla terrain.", 1);
        return;
    }
    TerrainBudget budget = calculate_terrain_budget(requested);
    float radius_cm = requested == 0 ? 4440.0f : requested * 100.0f;
    float radius_squared = radius_cm * radius_cm;
    memcpy(terrain_patches[0].replacement, &budget.candidates, 4);
    memcpy(terrain_patches[1].replacement, &budget.high, 4);
    memcpy(terrain_patches[2].replacement, &budget.low, 4);
    memcpy(terrain_patches[3].replacement, &budget.candidates, 4);
    memcpy(terrain_patches[4].replacement, &radius_squared, 4);
    int success = set_group(terrain_patches, COUNT(terrain_patches), 1);
    if (!success) {
        report(L"Terrain streaming patches unavailable. Check the Hearth log.", 1);
        return;
    }
    terrain_budget = budget;
    active_terrain_radius = requested;
    wchar_t line[220];
    _snwprintf(line, COUNT(line), L"Terrain streaming: %.1fm horizontal radius, %d high + %d low resource slots, %d candidates.",
               radius_cm / 100.0, budget.high, budget.low, budget.candidates);
    report(line, 0);

    HearthHookResult audit = { .size = sizeof(audit) };
    int status = calls->Install(MOD_ID, game + 0x1B81F7, game + 0x1B6AA0,
                               (void *)terrain_update, (void **)&next_terrain_update, &audit);
    if (status != 0 || !audit.handle || !next_terrain_update || (audit.flags & (8 | 16))) {
        if (audit.handle) hooks->Remove(MOD_ID, audit.handle);
        report(L"Terrain streaming diagnostics unavailable.", 0);
    }
}

static void apply_settings(void *user, uint32_t page, const double *values, uint32_t count)
{
    (void)user; (void)page;
    if (count != S_COUNT) return;
    AcquireSRWLockExclusive(&apply_lock);

    LONG requested_mode = (LONG)values[S_CULL];
    if (requested_mode < CULL_VANILLA || requested_mode > CULL_DIRECT_ULTRA) requested_mode = CULL_VANILLA;
    if (requested_mode != CULL_VANILLA && !frustum_handle) {
        report(L"Culling hook unavailable. Using vanilla culling.", 1);
        requested_mode = CULL_VANILLA;
    }

    /* Remove the Ultra-only gate bypass before removing its Direct base. */
    if (requested_mode != CULL_DIRECT_ULTRA && !set_group(ultra_patches, COUNT(ultra_patches), 0)) {
        report(L"Could not remove the Ultra patch. Keeping Direct Frustum Ultra active.", 1);
        requested_mode = CULL_DIRECT_ULTRA;
    }
    if (!set_group(direct_patches, COUNT(direct_patches), requested_mode >= CULL_DIRECT)) {
        report(L"Direct frustum patch unavailable. Check the Hearth log.", 1);
        (void)set_group(ultra_patches, COUNT(ultra_patches), 0);
        requested_mode = CULL_SIX_PLANES;
    }
    if (requested_mode == CULL_DIRECT_ULTRA && !set_group(ultra_patches, COUNT(ultra_patches), 1)) {
        report(L"Ultra patch unavailable. Using Direct frustum.", 1);
        requested_mode = CULL_DIRECT;
    }
    LONG requested_range = (LONG)values[S_RANGE];
    if (requested_range < 0 || requested_range > 250) requested_range = 0;
    LONG requested_margin = setting_integer(values[S_MARGIN], 0, 30, 5);
    InterlockedExchange(&margin_percent, requested_margin);
    InterlockedExchange(&range_m, requested_range);
    InterlockedExchange(&mode, requested_mode);

    if (!set_group(fade_patches, COUNT(fade_patches), values[S_FADE] >= 0.5))
        report(L"Obstruction fade setting could not be changed.", 1);
    if (!set_group(blur_patches, COUNT(blur_patches), values[S_BLUR] >= 0.5))
        report(L"Post-process blur setting could not be changed.", 1);
    LONG requested_veil = values[S_ROOM_VEIL] >= 0.5;
    if (requested_veil && !InterlockedCompareExchange(&veil_hooks_ready, 0, 0)) {
        report(L"Automatic room veil unavailable; using vanilla masks.", 1);
        requested_veil = 0;
    }
    InterlockedExchange(&auto_room_veil, requested_veil);
    LONG requested_fog = values[S_SOFT_FOG] >= 0.5;
    if (requested_fog && (!fog_decode_handle || !fog_globals_handle)) {
        report(L"Soft distance fog hooks unavailable.", 1);
        requested_fog = 0;
    }
    LONG start = setting_integer(values[S_FOG_START], -1, 250, -1);
    LONG end = setting_integer(values[S_FOG_END], 0, 250, 0);
    LONG red = setting_integer(values[S_FOG_RED], 0, 255, 0);
    LONG green = setting_integer(values[S_FOG_GREEN], 0, 255, 0);
    LONG blue = setting_integer(values[S_FOG_BLUE], 0, 255, 0);
    InterlockedExchange(&fog_start_m, start);
    InterlockedExchange(&fog_end_m, end);
    InterlockedExchange(&fog_rgb, (red << 16) | (green << 8) | blue);
    InterlockedExchange(&soft_fog, requested_fog);
    configure_procedural_sky(values[S_SKY] >= 0.5, values[S_SKY_FOG] >= 0.5);
    LONG strength = setting_integer(values[S_AMBIENT_STRENGTH], 0, 255, 10);
    LONG ambient_red = (setting_integer(values[S_AMBIENT_RED], 0, 255, 255)*strength + 127)/255;
    LONG ambient_green = (setting_integer(values[S_AMBIENT_GREEN], 0, 255, 255)*strength + 127)/255;
    LONG ambient_blue = (setting_integer(values[S_AMBIENT_BLUE], 0, 255, 255)*strength + 127)/255;
    InterlockedExchange(&ambient_fill, values[S_AMBIENT] >= 0.5 ? (ambient_red << 16) | (ambient_green << 8) | ambient_blue : 0);

    if (!set_group(texture_resolution_patches, COUNT(texture_resolution_patches), values[S_FULL_TEXTURES] >= 0.5))
        report(L"Full texture resolution setting could not be changed.", 1);
    LONG resolution_active = !!texture_resolution_patches[0].handle && !!texture_resolution_patches[1].handle;
    InterlockedExchange(&full_textures, resolution_active);
    LONG aniso_active = values[S_MAX_ANISO] >= 0.5;
    if (aniso_active && !anisotropy_handle) {
        report(L"Max anisotropic filtering hook unavailable.", 1);
        aniso_active = 0;
    }
    InterlockedExchange(&max_anisotropy, aniso_active);

    int requested_terrain = requested_terrain_radius(values);
    if (active_terrain_radius != -1 && requested_terrain != active_terrain_radius)
        report(L"Terrain streaming change saved. Restart the game to apply it.", 0);

    wchar_t line[220];
    _snwprintf(line, COUNT(line) - 1, L"Applied: culling=%ld range=%ldm direct=%d/%d ultra=%d fade patches=%d blur patches=%d/%d/%d veil auto=%ld soft fog=%ld.",
               requested_mode, requested_range, !!direct_patches[0].handle, !!direct_patches[1].handle,
               !!ultra_patches[0].handle, !!fade_patches[0].handle,
               !!blur_patches[0].handle, !!blur_patches[1].handle, !!blur_patches[2].handle,
               requested_veil, requested_fog);
    line[COUNT(line) - 1] = 0;
    report(line, 0);
    _snwprintf(line, COUNT(line) - 1, L"Fog settings: start=%ldm end=%ldm RGB=%ld,%ld,%ld; frustum margin=%ld%%.",
               start, end, red, green, blue, requested_margin);
    report(line, 0);
    _snwprintf(line, COUNT(line) - 1, L"Texture quality: full resolution=%ld, max anisotropy=%ld. Existing texture uploads require a restart.",
               resolution_active, aniso_active);
    report(line, 0);
    ReleaseSRWLockExclusive(&apply_lock);
}

__declspec(dllexport) void HearthModInitialize(const HearthInitV1 *ctx)
{
    if (!ctx || ctx->version != 1) return;
    log_line = ctx->log;
    game = (uint8_t *)GetModuleHandleW(NULL);
    HMODULE core = GetModuleHandleW(L"HearthCore.dll");
    if (!core) return;

    HearthGetApiFn get_address = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetAddressApi");
    HearthGetApiFn get_settings = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetSettingsApi");
    HearthGetApiFn get_hooks = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetHooksApi");
    HearthGetApiFn get_patch = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetPatchApi");
    HearthGetApiFn get_call = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetCallHookApi");
    HearthGetApiFn get_notify = (HearthGetApiFn)(void *)GetProcAddress(core, "HearthGetNotifyApi");
    notify = get_notify ? get_notify(1) : NULL;
    const HearthAddressApiV1 *address = get_address ? get_address(1) : NULL;
    if (!address || !address->Version() || wcscmp(address->Version(), GAME_VERSION) != 0) {
        report(L"Unsupported Exanima build. Graphics hooks were not installed.", 1);
        return;
    }
    settings = get_settings ? get_settings(1) : NULL;
    hooks = get_hooks ? get_hooks(1) : NULL;
    patches = get_patch ? get_patch(1) : NULL;
    const HearthCallHookApiV1 *calls = get_call ? get_call(1) : NULL;
    if (!settings || !hooks || !patches || !calls) {
        report(L"Hearth 0.9.32 graphics hook APIs unavailable.", 1);
        return;
    }

    if (!install_renderer_limits(game, calls, hooks, log_line))
        report(L"One or more renderer safety hooks could not be installed.", 1);
    install_room_veil_hooks(calls);
    if (!install_procedural_sky(game, calls, hooks, log_line))
        report(L"Procedural sky hook unavailable.", 1);

    static const uint8_t projection_signature[] = {0x53,0x56,0x48,0x8D,0x64,0x24,0x98,0x66};
    static const uint8_t frustum_signature[] = {0x53,0x57,0x56,0x48,0x8D,0x64,0x24,0x80};
    if (active_signature(0x9F2E0, projection_signature, sizeof(projection_signature)) &&
        active_signature(0x9F500, frustum_signature, sizeof(frustum_signature))) {
        refresh_projection = (ViewportFn)(game + 0x9F2E0);
        HearthHookResult result = { .size = sizeof(result) };
        int status = calls->Install(MOD_ID, game + 0x9FC5C, game + 0x9F500,
                                    (void *)viewport_frustum, (void **)&next_frustum, &result);
        if (status == 0 && result.handle && next_frustum && !(result.flags & (8 | 16))) {
            frustum_handle = result.handle;
        } else {
            if (result.handle) hooks->Remove(MOD_ID, result.handle);
            report(L"Could not install the viewport frustum hook.", 1);
        }
    }

    HearthHookResult decoder = { .size = sizeof(decoder) };
    HearthHookResult globals = { .size = sizeof(globals) };
    int decoder_status = calls->Install(MOD_ID, game + 0x1FA835, game + 0x1FA6F0,
                                        (void *)decode_shader, (void **)&next_decode_shader, &decoder);
    if (decoder_status == 0 && decoder.handle && next_decode_shader && !(decoder.flags & (8 | 16))) {
        int globals_status = calls->Install(MOD_ID, game + 0x20169F, game + 0x1FBEF0,
                                             (void *)render_globals, (void **)&next_render_globals, &globals);
        if (globals_status == 0 && globals.handle && next_render_globals && !(globals.flags & (8 | 16))) {
            fog_decode_handle = decoder.handle;
            fog_globals_handle = globals.handle;
        }
    }
    if (!fog_decode_handle || !fog_globals_handle) {
        if (globals.handle) hooks->Remove(MOD_ID, globals.handle);
        if (decoder.handle) hooks->Remove(MOD_ID, decoder.handle);
        report(L"Could not install the soft distance fog hooks.", 1);
    }

    HearthHookResult sector_result = { .size = sizeof(sector_result) };
    int sector_status = calls->Install(MOD_ID, game + 0x5B9E5, game + 0x79E60,
                                      (void *)sector_visibility, (void **)&next_sector_test, &sector_result);
    if (sector_status == 0 && sector_result.handle && next_sector_test && !(sector_result.flags & (8 | 16))) {
        sector_test_handle = sector_result.handle;
    } else {
        if (sector_result.handle) hooks->Remove(MOD_ID, sector_result.handle);
        report(L"Could not install the vertical room bounds fix.", 1);
    }

    HearthHookResult texture_filter = { .size = sizeof(texture_filter) };
    int filter_status = calls->Install(MOD_ID, game + 0x737A9, game + 0x72A60,
                                      (void *)asset_anisotropy, (void **)&next_asset_anisotropy, &texture_filter);
    if (filter_status == 0 && texture_filter.handle && next_asset_anisotropy && !(texture_filter.flags & (8 | 16))) {
        anisotropy_handle = texture_filter.handle;
    } else {
        if (texture_filter.handle) hooks->Remove(MOD_ID, texture_filter.handle);
        report(L"Could not install the resource texture filtering hook.", 1);
    }
    HearthHookResult texture_audit = { .size = sizeof(texture_audit) };
    int audit_status = calls->Install(MOD_ID, game + 0x71AA6, game + 0x73580,
                                     (void *)queued_texture, (void **)&next_queued_texture, &texture_audit);
    if (audit_status == 0 && texture_audit.handle && next_queued_texture && !(texture_audit.flags & (8 | 16))) {
        texture_audit_handle = texture_audit.handle;
    } else {
        if (texture_audit.handle) hooks->Remove(MOD_ID, texture_audit.handle);
        report(L"Texture upload diagnostics unavailable.", 0);
    }

    HearthPageV1 page = { sizeof(HearthPageV1), 1, MOD_ID, L"Enhanced Graphics Settings", NULL,
                          S_COUNT, 0, defs, apply_settings, NULL, L"0.7.3" };
    int handle = settings->RegisterPage(&page);
    if (handle <= 0) {
        remove_renderer_limits(hooks);
        remove_room_veil_hooks();
        remove_procedural_sky(hooks);
        if (frustum_handle) hooks->Remove(MOD_ID, frustum_handle);
        if (fog_globals_handle) hooks->Remove(MOD_ID, fog_globals_handle);
        if (fog_decode_handle) hooks->Remove(MOD_ID, fog_decode_handle);
        if (sector_test_handle) hooks->Remove(MOD_ID, sector_test_handle);
        if (anisotropy_handle) hooks->Remove(MOD_ID, anisotropy_handle);
        if (texture_audit_handle) hooks->Remove(MOD_ID, texture_audit_handle);
        report(L"Could not register the graphics settings page.", 1);
        return;
    }
    double values[S_COUNT];
    for (uint32_t i = 0; i < S_COUNT; ++i) {
        values[i] = defs[i].defValue;
        settings->GetValue((uint32_t)handle, i, &values[i]);
    }
    apply_settings(NULL, (uint32_t)handle, values, S_COUNT);
    initialize_terrain(requested_terrain_radius(values), calls);
    report(L"Enhanced Graphics Settings 0.7.3 loaded.", 0);
}
