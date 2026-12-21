#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>
#include "renderer_limits.h"

#define OWNER L"HearthEnhancedGraphics"
#define GI_INDEX_RVA 0x56e6a0u
#define GI_DRAW_RETURN 0x1f7ec3u
#define GI_GRID_SIDE 8u
#define GI_GRID_QUADS (GI_GRID_SIDE * GI_GRID_SIDE + 1u)
#define NATIVE_QUADS 64u
#define VERTEX_CAPACITY 4096u
#define INDEX_CAPACITY (VERTEX_CAPACITY / 4u * 6u)
#define GI_MAX_LIGHTS 12
#define GI_CELL_BYTES 200u
#define GL_TRIANGLES_VALUE 4u
#define GL_UNSIGNED_SHORT_VALUE 0x1403u

typedef void *(*ResolveFn)(const char *);
typedef void (*GiSectorFn)(uint8_t *);
typedef void (*PrepareVerticesFn)(int);
typedef void (APIENTRY *DrawInstancedFn)(unsigned, int, unsigned, const void *, int);

static uint8_t *game;
static HearthLogFn log_line;
static ResolveFn next_resolve;
static GiSectorFn next_gi_sector;
static DrawInstancedFn native_draw;
static uint32_t resolve_handle, sector_handle;
static uint16_t quad_indices[INDEX_CAPACITY];
static volatile LONG repaired_draws, rejected_draws, rejected_lights;

static void log_event(volatile LONG *counter, const wchar_t *reason, unsigned value)
{
    LONG total = InterlockedIncrement(counter);
    if (total != 1 && (total & (total - 1)) != 0) return;
    if (log_line) {
        wchar_t message[180];
        swprintf(message, 180, L"[EnhancedGraphics] Renderer limits: %ls (%u, total %ld).",
                 reason, value, total);
        log_line(message);
    }
}

static void build_quad_indices(void)
{
    for (unsigned quad = 0; quad < VERTEX_CAPACITY / 4u; ++quad) {
        unsigned vertex = quad * 4u;
        unsigned index = quad * 6u;
        quad_indices[index] = (uint16_t)vertex;
        quad_indices[index + 1] = (uint16_t)(vertex + 1);
        quad_indices[index + 2] = (uint16_t)(vertex + 2);
        quad_indices[index + 3] = (uint16_t)vertex;
        quad_indices[index + 4] = (uint16_t)(vertex + 2);
        quad_indices[index + 5] = (uint16_t)(vertex + 3);
    }
}

/* GI generates one reserved quad followed by at most 64 cells. The original
   pointer is only an address calculation, never dereference the undersized
   table. The replacement has the capacity of the shared native vertex buffer. */
static int gi_index_span(uintptr_t original, int count, unsigned *first, unsigned *vertices)
{
    uintptr_t base = (uintptr_t)game + GI_INDEX_RVA;
    if (original < base || count <= 0 || count % 6 != 0) return 0;
    uintptr_t bytes = original - base;
    if (bytes % (6u * sizeof(uint16_t)) != 0) return 0;
    uintptr_t offset = bytes / sizeof(uint16_t);
    const unsigned generated_indices = GI_GRID_QUADS * 6u;
    if (offset < 6u || offset >= generated_indices ||
        (unsigned)count > generated_indices - offset) return 0;
    unsigned end = (unsigned)offset + (unsigned)count;
    if (end > INDEX_CAPACITY || end / 6u * 4u > VERTEX_CAPACITY) return 0;
    *first = (unsigned)offset;
    *vertices = end / 6u * 4u;
    return 1;
}

static void draw_gi_indices(unsigned mode, int count, unsigned type,
                            const void *indices, int instances)
{
    unsigned first, vertices;
    if (mode != GL_TRIANGLES_VALUE || type != GL_UNSIGNED_SHORT_VALUE ||
        instances < 0 || !gi_index_span((uintptr_t)indices, count, &first, &vertices)) {
        log_event(&rejected_draws, L"invalid GI index range skipped", count < 0 ? 0u : (unsigned)count);
        return;
    }
    if (instances == 0) return;
    if (first + (unsigned)count > NATIVE_QUADS * 6u)
        log_event(&repaired_draws, L"expanded GI quad table used", first / 6u);

    /* The optional streaming VBO path uploads only the passed prefix. Its
       original call uploads indexCount vertices; offset draws need the prefix
       through the last referenced vertex. The client-array path needs no upload. */
    if (game[0x58ec10] && vertices > (unsigned)count) {
        PrepareVerticesFn prepare = (PrepareVerticesFn)(game + 0x1f91d0);
        prepare((int)vertices);
    }
    native_draw(mode, count, type, quad_indices + first, instances);
}

static void APIENTRY draw_instanced(unsigned mode, int count, unsigned type,
                                    const void *indices, int instances)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0) - (uintptr_t)game;
    if (caller == GI_DRAW_RETURN) {
        draw_gi_indices(mode, count, type, indices, instances);
        return;
    }
    native_draw(mode, count, type, indices, instances);
}

static void *resolve_instanced(const char *name)
{
    void *resolved = next_resolve(name);
    if (resolved && name && strcmp(name, "glDrawElementsInstanced") == 0) {
        native_draw = (DrawInstancedFn)resolved;
        if (log_line) log_line(L"[EnhancedGraphics] GI index expansion active: glDrawElementsInstanced.");
        return (void *)draw_instanced;
    }
    return resolved;
}

static int readable_region(const void *pointer, size_t length)
{
    MEMORY_BASIC_INFORMATION region;
    uintptr_t start = (uintptr_t)pointer;
    if (!pointer || !VirtualQuery(pointer, &region, sizeof(region))) return 0;
    if (region.State != MEM_COMMIT || (region.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    uintptr_t base = (uintptr_t)region.BaseAddress;
    return start >= base && start - base <= region.RegionSize &&
        length <= region.RegionSize - (start - base);
}

static int32_t read_i32(const uint8_t *p)
{
    int32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint8_t *read_ptr(const uint8_t *p)
{
    uint8_t *value;
    memcpy(&value, p, sizeof(value));
    return value;
}

/* 0x1f6160 builds a 12-pointer stack array and 12-light groups. The cell
   producer already caps its 200-byte records at 12; an optional primary
   light occupies one slot before those cell lights are appended.
   The non-grid path copies the room list directly into one 12-light group. */
static int gi_light_input_valid(const uint8_t *sector, unsigned *bad_count)
{
    if (!readable_region(sector, 0xb8)) return 0;
    uint8_t *room = read_ptr(sector + 0xb0);
    if (!readable_region(room, 0x2f0)) return 0;
    if (!(read_i32(room + 0xc) & 0x2000000)) {
        int count = read_i32(room + 0x1f0);
        if (count < 0 || count > GI_MAX_LIGHTS) {
            *bad_count = (unsigned)count;
            return 0;
        }
        return 1;
    }

    const uint8_t *lighting = read_ptr(sector + 0xa8);
    const uint8_t *texture = read_ptr(sector + 8);
    const uint8_t *mask = read_ptr(sector + 0x30);
    const uint8_t *cells = read_ptr(room + 0x2e0);
    int width = read_i32(room + 0x2e8), height = read_i32(room + 0x2ec);
    int x = read_i32(sector + 0x10), y = read_i32(sector + 0x14);
    if (width <= 0 || height <= 0 || x < 0 || y < 0 || x >= width || y >= height ||
        !readable_region(lighting, 0x15a) || !readable_region(texture, 0x14)) return 0;
    size_t cell_count = (size_t)width * (size_t)height;
    if (cell_count > SIZE_MAX / GI_CELL_BYTES) return 0;
    size_t origin = (size_t)y * (size_t)width + (size_t)x;
    size_t mask_span = (GI_GRID_SIDE - 1u) * (size_t)width + GI_GRID_SIDE;
    const uint8_t *depth = read_ptr(lighting + 0xc8);
    if (!readable_region(mask, mask_span) || !readable_region(depth, cell_count) ||
        !readable_region(cells, cell_count * GI_CELL_BYTES)) return 0;

    int available = GI_MAX_LIGHTS - (lighting[0x159] != 0);
    int layers = read_i32(texture + 0x10);
    for (unsigned row = 0; row < GI_GRID_SIDE; ++row) {
        for (unsigned col = 0; col < GI_GRID_SIDE; ++col) {
            size_t relative = (size_t)row * (size_t)width + col;
            if (!mask[relative]) continue;
            if (row >= (unsigned)(height - y) || col >= (unsigned)(width - x)) return 0;
            size_t cell = origin + relative;
            if (layers <= depth[cell]) continue;
            int count = read_i32(cells + cell * GI_CELL_BYTES);
            if (count < 0 || count > available) {
                *bad_count = count < 0 ? 0u : (unsigned)count + (lighting[0x159] != 0);
                return 0;
            }
        }
    }
    return 1;
}

static void gi_sector(uint8_t *sector)
{
    unsigned bad_count = 0;
    if (!gi_light_input_valid(sector, &bad_count)) {
        log_event(&rejected_lights, L"unsafe GI light input skipped", bad_count);
        return;
    }
    next_gi_sector(sector);
}

static int install_limit_hook(const HearthCallHookApiV1 *calls, const HearthHooksApiV1 *hooks,
                              uint32_t site, uint32_t target, void *replacement,
                              void **next, uint32_t *handle)
{
    HearthHookResult result = { .size = sizeof(result) };
    int status = calls->Install(OWNER, game + site, game + target, replacement, next, &result);
    if (status == 0 && result.handle && *next && !(result.flags & (8 | 16))) {
        *handle = result.handle;
        return 1;
    }
    if (result.handle) hooks->Remove(OWNER, result.handle);
    return 0;
}

int install_renderer_limits(uint8_t *image, const HearthCallHookApiV1 *calls,
                            const HearthHooksApiV1 *hooks, HearthLogFn log)
{
    game = image;
    log_line = log;
    build_quad_indices();
    int index_ok = install_limit_hook(calls, hooks, 0x1f17d, 0x1e1e0,
                                      (void *)resolve_instanced, (void **)&next_resolve,
                                      &resolve_handle);
    int lights_ok = install_limit_hook(calls, hooks, 0x1f8f23, 0x1f6ed0,
                                       (void *)gi_sector, (void **)&next_gi_sector,
                                       &sector_handle);
    if (log_line) {
        if (index_ok) log_line(L"[EnhancedGraphics] GI quad indices: 64 -> 1024 allocated; 65 generated quad limit checked.");
        if (lights_ok) log_line(L"[EnhancedGraphics] GI fixed light-array preflight installed (12 lights).");
    }
    return index_ok && lights_ok;
}

void remove_renderer_limits(const HearthHooksApiV1 *hooks)
{
    if (sector_handle) hooks->Remove(OWNER, sector_handle);
    if (resolve_handle) hooks->Remove(OWNER, resolve_handle);
    sector_handle = resolve_handle = 0;
}
