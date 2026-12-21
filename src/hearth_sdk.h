/*
 * hearth_sdk.h - the interface between Hearth Loader and its mods.
 * Copyright (c) 2026 ColtonDev. MIT License.
 *
 * A Hearth mod is a 64-bit DLL in HearthLoader\Mods with a manifest next to it:
 *
 *     MyMod.dll
 *     MyMod.hearth.ini      [Mod]
 *                           Id=MyMod            (letters, digits, _ and -)
 *                           Name=My Mod
 *                           Version=1.0.0
 *                           Author=you
 *                           RequiredHearth=1
 *                           Depends=OtherModId,AnotherId   (optional)
 *                           Tags=Experimental, Maps       (optional, Hearth 0.9.32+: your mod's labels in the
 *                                 F10 menu's mod lists. Any text, split by commas;
 *                                 up to 255 characters in all, 63 per tag. Players
 *                                 can show only the mods with a tag. Two have their
 *                                 own colour and meaning: "Experimental" (red) and
 *                                 "Early Access" (amber); any other tag is shown
 *                                 plain, with "a label from the mod's author" when
 *                                 hovered. A long tag is cut short with "..." and
 *                                 shown in full when hovered. Plain English letters
 *                                 show best: accented letters show as their plain
 *                                 letter, other scripts as "?". Save the file as
 *                                 UTF-16 (Notepad: "UTF-16 LE") for accents.)
 *                           NexusUrl=https://...           (optional, 0.9.32+: link buttons on the
 *                           ModHoldUrl=https://...          mod's page in the F10 menu)
 *
 * Hearth calls the mod's exported HearthModInitialize once, on the game's main
 * thread, before any game code has run. Keep it short: register settings,
 * install hooks, start your own threads.
 */
#pragma once
#include <stdint.h>
#include <wchar.h>

#define HEARTH_API_VERSION 1

/* ---- start-up ------------------------------------------------------------ */
typedef void (*HearthLogFn)(const wchar_t *msg);         /* one line to the Hearth log */

typedef struct {
    uint32_t       size;       /* sizeof(HearthInitV1) = 0x28 */
    uint32_t       version;    /* 1 */
    HearthLogFn    log;
    const wchar_t *configDir;  /* HearthLoader\Config\<mod id>: your settings and data */
    void          *reserved;
    const wchar_t *loaderDir;  /* HearthLoader */
} HearthInitV1;

/* export from your DLL:  __declspec(dllexport) void HearthModInitialize(const HearthInitV1 *ctx); */
typedef void (*HearthModInitializeFn)(const HearthInitV1 *ctx);

/* ---- settings pages (HearthGetSettingsApi(1)) -----------------------------
 * A page of up to 64 settings appears in Hearth's settings window (F10).
 * Values are saved to HearthLoader\Config\<page id>\<page id>.ini, [Settings]. */
enum { HEARTH_BOOL = 1, HEARTH_INT = 2, HEARTH_FLOAT = 3, HEARTH_KEY = 4, HEARTH_BUTTON = 5 };
/* HEARTH_BUTTON (Hearth 0.9.2+): a row with a button (its text: shortLabel, or "Go").
 * Pressing it acts at once - no Apply - by adding 1 to the setting's value, which
 * starts at 0 each session and is never saved. Poll it with GetValue and act when
 * it goes up. defValue/min/max/step are ignored; Commit leaves it alone. */

/* Named choices (Hearth 0.9.5+): a HEARTH_INT setting whose help2 starts with
 * "choices:" is shown as one button per value instead of a slider, labelled
 * from the list: L"choices:Top left|Top right|Bottom left|Bottom right" with
 * min 1, max 4 gives four buttons for 1..4 (up to 8). The value is still the
 * number, so older Hearth versions simply show a slider. */
/* Greyed-out rows (Hearth 0.9.9+): a setting whose help2 is "needs:<id>", where
 * <id> is a BOOL setting on the same page, is shown dimmed and can't be changed
 * until that switch is on, e.g. L"needs:PerLevel". Older versions ignore it.
 * "needs:!<id>" (Hearth 0.9.10+) is the other way round: dimmed while the switch is on. */
/* Section headings (Hearth 0.9.9+): a setting whose help2 is "section:<name>" gets
 * a heading and a divider line drawn above it, e.g. L"section:Added enemies".
 * Older versions ignore it. */
/* Tags can be joined with ';' before the rest of help2, e.g.
 * L"section:Added enemies;needs:CustomAdded" or L"needs:CustomAdded;choices:A|B|C"
 * (Hearth 0.9.9+; older versions show such a row as a plain slider). */
/* HEARTH_KEY settings are key bindings. They appear in the menu's Keybinds tab
 * (not on the page itself), where the player clicks one and presses the new
 * key; the change is saved at once. A page with only key settings gets no tab
 * of its own. The value is  vk | (modifiers << 8)  - vk is a Windows
 * virtual-key code (VK_F7, 'M', VK_MBUTTON...), modifiers are the HEARTH_MOD_*
 * bits, and 0 means no key. Set defValue to the default, e.g.
 * HEARTH_KEY_VALUE(VK_F7, HEARTH_MOD_SHIFT); min/max/step are ignored. The ini
 * keeps it as text ("Shift+F7", "None") so players can also edit the file.
 * Read the value with GetValue (polling every half second or so is fine) and
 * check the key yourself, e.g. with GetAsyncKeyState. While the player is
 * choosing a key, HearthInputCaptured() returns 1: ignore your keys then. */
enum { HEARTH_MOD_CTRL = 1, HEARTH_MOD_SHIFT = 2, HEARTH_MOD_ALT = 4 };
#define HEARTH_KEY_VALUE(vk, mods) ((double)(((unsigned)(vk) & 0xFF) | (((unsigned)(mods) & 7) << 8)))
#define HEARTH_KEY_VK(value)       ((unsigned)(value) & 0xFF)
#define HEARTH_KEY_MODS(value)     (((unsigned)(value) >> 8) & 7)
/* export: int HearthInputCaptured(void) - 1 while Hearth's menu is waiting for a
 * key to bind (and until that key is let go), and (Hearth 0.9+) while a text box
 * in the menu has the keyboard. Look it up with GetProcAddress. */
typedef int (*HearthInputCapturedFn)(void);
/* export (Hearth 0.9.6+): int HearthMenuOpen(void) - 1 while Hearth's F10 menu or a
 * full-screen panel (such as Map System's full map) is showing. Mods that draw
 * windows of their own over the game should hide them then. */
typedef int (*HearthMenuOpenFn)(void);
/* export (Hearth 0.9.8+): int HearthMenuState(void) - 0 = closed, 1 = the F10 menu,
 * 2 = a full-screen panel (such as the full map). */
typedef int (*HearthMenuStateFn)(void);
/* export (Hearth 0.9.8+): int HearthMenuNav(int action) - moves a highlight through
 * the F10 menu, for controllers: the tab list, then the tab's settings, mods, keys or
 * a mod panel's buttons, choices, sliders and lists (OK steps into a list, Back out).
 * The highlight shows from the first call and hides when the mouse moves; while it's
 * hidden, OK and Back return 0 (so a controller can click with the pointer instead).
 * Returns 0 if the menu isn't open. */
enum { HEARTH_NAV_UP, HEARTH_NAV_DOWN, HEARTH_NAV_LEFT, HEARTH_NAV_RIGHT, HEARTH_NAV_OK,
       HEARTH_NAV_BACK, HEARTH_NAV_TAB_PREV, HEARTH_NAV_TAB_NEXT };
typedef int (*HearthMenuNavFn)(int action);
/* export (Hearth 0.9.8+): void HearthSetMessageTop(int pixels) - a mod showing a bar
 * across the top of the game window passes its bottom edge (window pixels; 0 = none)
 * so Hearth's messages appear below it. */
typedef void (*HearthSetMessageTopFn)(int pixels);

typedef struct {
    uint32_t       size;       /* sizeof(HearthSettingV1) = 0x50 */
    uint32_t       type;       /* HEARTH_BOOL / HEARTH_INT / HEARTH_FLOAT / HEARTH_KEY / HEARTH_BUTTON */
    const wchar_t *id;         /* [A-Za-z0-9_-], up to 31 characters; the ini key */
    const wchar_t *label;      /* shown in the window; NULL = id */
    const wchar_t *shortLabel; /* optional shorter label */
    const wchar_t *help;       /* explanation shown when the setting is selected */
    const wchar_t *help2;      /* optional second line */
    double         defValue, minValue, maxValue, step;
} HearthSettingV1;

typedef void (*HearthApplyFn)(void *user, uint32_t page, const double *values, uint32_t count);

typedef struct {
    uint32_t               size;      /* sizeof(HearthPageV1) = 0x48 (0x40 before Hearth 0.9.32; both are accepted) */
    uint32_t               version;   /* 1 */
    const wchar_t         *id;        /* [A-Za-z0-9_-], up to 47 characters */
    const wchar_t         *title;     /* name in the window's list */
    const wchar_t         *subtitle;  /* not shown from Hearth 0.9.32 (older ones show it beside the title) */
    uint32_t               count;     /* 1..64 */
    uint32_t               pad;
    const HearthSettingV1 *settings;
    HearthApplyFn          onApply;   /* optional: called after the player applies */
    void                  *user;
    const wchar_t         *modVersion; /* Hearth 0.9.32+, optional: the version shown on this page's card in the
                                          menu, e.g. L"1.0.4". Leave it NULL to show your .hearth.ini's Version.
                                          Set it when your DLL carries other mods built in, so each of their
                                          pages shows its own version. Older loaders ignore it. */
} HearthPageV1;

typedef struct {
    uint32_t size, version;
    int      (*RegisterPage)(const HearthPageV1 *page);                   /* > 0: page handle; -2: id taken */
    uint32_t (*PageCount)(void);
    void    *(*PageRecord)(uint32_t index);                              /* loader-internal; don't rely on its layout */
    int      (*GetValue)(uint32_t page, uint32_t index, double *out);     /* 0 = ok */
    int      (*Commit)(uint32_t page, const double *values, uint32_t count); /* set and save; 0 = ok */
} HearthSettingsApiV1;

/* ---- managed hooks (HearthGetHooksApi(1)) ----------------------------------
 * Ask the loader to change the game instead of patching it yourself: it checks
 * the game code first, refuses clashes with other mods, and can undo it all. */
typedef struct {
    uint32_t size, version;    /* sizeof = 0x38, 1 */
    void   **slot;             /* a function pointer inside Exanima.exe */
    void    *expected;         /* the value it must hold now */
    void    *replacement;
    uint64_t sigLen;           /* 0..8: check this many bytes at `expected` ... */
    uint8_t  sig[8];           /* ... against these */
    void   **next;             /* Hearth 0.9.10+, optional: the address of your "call on" variable.
                                  Set it and other mods that set it may hook the same slot: Hearth
                                  stacks them and fills *next with what to call on (the game's
                                  function or the mod below you). Always call on through it.
                                  Leave it NULL for the old rule (one mod per slot). */
} HearthPtrHookRequest;

typedef struct {
    uint32_t size;             /* set to sizeof(HearthHookResult) = 0x20 */
    uint32_t handle;           /* nonzero when installed */
    uint32_t state;            /* 1 = active */
    uint32_t win32;            /* Windows error, if any */
    uint32_t flags;            /* 2 = it was already installed for you; 4 = shared with other mods;
                                  0.9.31+: 8 = installed, but the memory's protection couldn't be put back;
                                  16 = installed, but Windows reported the instruction cache flush as failed */
    uint32_t reserved[3];
} HearthHookResult;
/* What the hook functions return: 0 = done, or one of these. HOOKS.md (in the SDK download; docs/HOOKS.md in the source)
   has the details: guarantees, threads, removal, limits. */
enum { HEARTH_HOOK_ERR_ARGS = -1, HEARTH_HOOK_ERR_MISMATCH = -3, HEARTH_HOOK_ERR_CONFLICT = -4, HEARTH_HOOK_ERR_CHANGED = -5,
       HEARTH_HOOK_ERR_PROTECT = -6, HEARTH_HOOK_ERR_NOTFOUND = -7,
       HEARTH_HOOK_ERR_VERIFY = -8,      /* 0.9.31+: the write didn't read back; the original bytes were put back */
       HEARTH_HOOK_ERR_BUSY = -9,        /* 0.9.31+: a game thread kept stopping inside that instruction; nothing changed */
       HEARTH_HOOK_ERR_GAME = -10,
       HEARTH_HOOK_ERR_FULL = -11,       /* 0.9.31+: the hook table is full */
       HEARTH_HOOK_ERR_UNKNOWN_SITE = -20, HEARTH_HOOK_ERR_STUB = -23, HEARTH_HOOK_ERR_INCOMPLETE = -30 };

typedef struct {
    uint32_t size;             /* set to 0x10 */
    uint32_t released, remaining, win32;
} HearthReleaseResult;

typedef struct {
    uint32_t size, version;
    int (*InstallPointer)(const wchar_t *owner, const HearthPtrHookRequest *req, HearthHookResult *res);
    int (*Remove)(const wchar_t *owner, uint32_t handle);
    int (*ReleaseOwner)(const wchar_t *owner, HearthReleaseResult *res);  /* undo everything for `owner` */
    int (*Query)(const wchar_t *owner, uint32_t handle, HearthHookResult *res);
    int (*Reserved)(void);
} HearthHooksApiV1;

/* ---- general CALL hooks (HearthGetCallHookApi(1)) ---------------------------
 * Redirect any CALL instruction (E8 rel32) in Exanima.exe to your function.
 * Hearth checks the call goes to `expected` first. If another mod already
 * redirected the same call through this service, your hook goes in front and
 * *next is set to that mod's function, so both run: always call on through
 * *next, never straight to the game. Undo with Remove/ReleaseOwner, in any
 * order from 0.9.31 (taking yours out from under another mod points that mod
 * past it). Installing and removing is safe while the game runs: Hearth
 * pauses the game's other threads for the moment the CALL is rewritten.
 * Example:
 *   static uint64_t (*next_fn)(void *);
 *   static uint64_t my_fn(void *a) { ...; return next_fn(a); }
 *   api->Install(L"MyMod", exe + 0x123456, exe + 0x0ABCDE, (void *)my_fn, (void **)&next_fn, &res);
 */
typedef struct {
    uint32_t size, version;
    int (*Install)(const wchar_t *owner, uint8_t *site, void *expected, void *replacement, void **next, HearthHookResult *res);
} HearthCallHookApiV1;

/* ---- code patches (HearthGetPatchApi(1), Hearth 0.9.31+) --------------------
 * For a change that isn't a CALL's target or a pointer: a few bytes of the
 * game's code (an immediate, a displacement, one instruction swapped for
 * another of the same length). Hearth checks the expectLen bytes at `at`
 * against `expect`, refuses a patch that overlaps any other mod's hook or
 * patch, writes `len` bytes (1-16) at at + offset with the game's other
 * threads paused, and keeps the original bytes: Remove / ReleaseOwner (the
 * hooks API) put them back. One mod per byte: patches don't share. Asking for
 * the same patch again returns its handle (flag 2). Older loaders don't have
 * it (GetProcAddress returns NULL): patch nothing, or do it yourself there.
 * Example - the 4-byte value of `mov dword [rax+2Ch], imm32` (C7 40 2C imm32):
 *   static const uint8_t want[3] = { 0xC7, 0x40, 0x2C }; uint32_t v = 0x260;
 *   api->Patch(L"MyMod", exe + 0x137CA1, want, 3, 3, &v, 4, &res);
 */
typedef struct {
    uint32_t size, version;
    int (*Patch)(const wchar_t *owner, uint8_t *at, const void *expect, uint32_t expectLen, uint32_t offset,
                 const void *bytes, uint32_t len, HearthHookResult *res);
} HearthPatchApiV1;

/* ---- messages (HearthGetNotifyApi(1)) ----------------------------------------
 * Tell the player something: a short line at the top of the game window for a
 * few seconds (the player can turn messages off on the "Hearth Loader" page).
 * Also logged. kind: HEARTH_NOTE_INFO, _GOOD or _BAD (the message's colour);
 * add HEARTH_NOTE_LOG_ONLY for the log only. Hearth 0.9.31+ plays no sounds
 * (before, _GOOD chimed and _BAD played a warning unless you added
 * HEARTH_NOTE_SILENT, which is still accepted). Any thread. */
enum { HEARTH_NOTE_INFO = 0, HEARTH_NOTE_GOOD = 1, HEARTH_NOTE_BAD = 2, HEARTH_NOTE_SILENT = 0x100, HEARTH_NOTE_LOG_ONLY = 0x200 };
typedef struct {
    uint32_t size, version;
    void (*Notify)(const wchar_t *text, int kind);
} HearthNotifyApiV1;

/* ---- camera CALL hooks (HearthGetCameraHookHost(1)) ------------------------
 * Redirect one of the game's known camera/movement/head CALL instructions to
 * your function. Begin, install each, then Commit. */
typedef struct {
    uint32_t size, version;
    int (*Begin)(const wchar_t *owner);
    int (*InstallCall)(const wchar_t *owner, uint8_t *site, void *target, HearthHookResult *res);
    int (*Commit)(const wchar_t *owner);
} HearthCameraHostV1;


/* ---- your own tab in the F10 menu (HearthGetPanelApi(1)) -------------------
 * For mods that need more than switches and sliders. Register a panel with a
 * draw function; while the player has your tab open, Hearth calls it every
 * frame (on the game's render thread) with a set of simple controls. Controls
 * are laid out top to bottom; SameLine puts the next one beside the previous.
 * Sizes are in pixels at 1080p and scale with the window. Keep the function
 * quick: no file or game-saving work in it, hand that to your own thread. */
typedef struct HearthUiCtx HearthUiCtx;          /* only valid inside your draw function */
enum { HEARTH_TEXT_NORMAL, HEARTH_TEXT_DIM, HEARTH_TEXT_ACCENT, HEARTH_TEXT_HEADING, HEARTH_TEXT_WARNING };
typedef const wchar_t *(*HearthRowTextFn)(void *user, int row);
struct HearthCanvasIo;

typedef struct {
    uint32_t size, version;
    void (*Text)(HearthUiCtx *c, const wchar_t *text, int style);                     /* wrapped text */
    int  (*Button)(HearthUiCtx *c, const wchar_t *label, int primary, int enabled);   /* 1 = clicked */
    int  (*Choice)(HearthUiCtx *c, const wchar_t *const *options, int count, int *selected); /* 1 = changed */
    int  (*Search)(HearthUiCtx *c, wchar_t *buf, int cap, const wchar_t *placeholder);       /* 1 = changed; gets the keyboard */
    int  (*List)(HearthUiCtx *c, int rows, HearthRowTextFn rowText, void *user,
                 int *selected, int spaceBelow);  /* fills the height left minus spaceBelow; 1 = row activated (double-click/Enter) */
    void (*SameLine)(HearthUiCtx *c);
    void (*Space)(HearthUiCtx *c, int pixels);
    void (*Help)(HearthUiCtx *c, const wchar_t *text);                                 /* text for the help box */
    /* version 2 (Hearth 0.8+; check ui->size before using): a labelled number with
       -/+ buttons, a draggable bar and the mouse wheel. fmt like L"%.2f" (NULL = that).
       1 = the value changed this frame. */
    int  (*Slider)(HearthUiCtx *c, const wchar_t *label, double *value, double min, double max, double step, const wchar_t *fmt);
    /* version 3 (Hearth 0.9+): a picture you draw yourself, filling the width and the
       height left minus spaceBelow. pixels: w*h of 0xAARRGGBB (NULL = just the frame),
       stretched over the area. io (optional) reports the area's size in screen pixels
       (draw at that size next frame for a sharp picture) and the mouse over it. */
    int  (*Canvas)(HearthUiCtx *c, const uint32_t *pixels, int w, int h, int spaceBelow, struct HearthCanvasIo *io);
} HearthUiV1;

typedef struct HearthCanvasIo {
    uint32_t size;               /* set to sizeof(HearthCanvasIo) */
    int width, height;           /* the area on screen, in pixels */
    float mouseX, mouseY;        /* mouse in the area, in pixels from its top left */
    int hover;                   /* 1 = the mouse is over the area */
    int wheel;                   /* wheel notches over the area this frame (+ = away from you) */
    int down, pressed, released; /* left button: held / went down over the area / let go */
    int rightPressed;            /* right button went down over the area */
    float dragX, dragY;          /* mouse movement this frame while dragging with the left button */
    /* Added in Hearth 0.9.30 (optional). Set it to a number that changes whenever your picture changes, and keep it the same
       while the picture stays the same; Hearth then skips sending the picture to the graphics card on frames where nothing
       changed. Leave it at 0 to have the picture sent every frame, as before. Older loaders ignore it. */
    uint32_t serial;
} HearthCanvasIo;
/* the size of HearthCanvasIo before 0.9.30; mods built against an older SDK pass this size */
#define HEARTH_CANVAS_IO_V1_SIZE ((uint32_t)(sizeof(uint32_t) + 2 * sizeof(int) + 2 * sizeof(float) + 6 * sizeof(int) + 2 * sizeof(float)))

typedef void (*HearthPanelDrawFn)(void *user, const HearthUiV1 *ui, HearthUiCtx *ctx);

/* Hearth 0.9.29+: how a screen made with RegisterScreenEx looks (any field 0 = as a plain screen). */
enum { HEARTH_SCREEN_CLEAR_CANVAS = 1,   /* its canvases draw no background or frame of their own: the see-through
                                            parts of a picture show the screen (and the game) behind */
       HEARTH_SCREEN_NO_TITLE = 2,       /* no title line; the close cross stays, top right, over the content */
       HEARTH_SCREEN_LOCKED = 4,         /* Hearth 0.9.31+ (panel API version 4): no close cross, and Esc, F10 and a gamepad's
                                            back don't close it - only the mod's Close(). For a choice the player has to make. */
       HEARTH_SCREEN_NO_FRAME = 8 };     /* Hearth 0.9.31+ (panel API version 4): no background, frame or border of its own -
                                            the mod's pictures are all there is (with dimAlpha 1, on black) */
typedef struct HearthScreenStyle {
    uint32_t size;               /* set to sizeof(HearthScreenStyle) */
    float width, height;         /* share of the game window, 0.2 - 1, centred (0 = the whole window) */
    float backAlpha;             /* the screen's own background: 0 = none ... 1 = solid (plain: 0.97) */
    float dimAlpha;              /* how dark the game behind is made: 0 = not at all ... 1 = black (plain: 0.55);
                                    a negative number = 0 (0 itself means "as plain") */
    uint32_t backColor;          /* 0xRRGGBB for that background (0 = the menu's own) */
    uint32_t flags;              /* HEARTH_SCREEN_... */
    float fadeSeconds;           /* fades in when it opens and out when it closes, over this long (0 = at once) */
} HearthScreenStyle;

typedef struct {
    uint32_t size, version;
    int  (*RegisterPanel)(const wchar_t *id, const wchar_t *title, HearthPanelDrawFn draw, void *user); /* > 0 = ok */
    int  (*Open)(const wchar_t *id);    /* open the menu on this tab; 0 = the in-game menu isn't available */
    int  (*IsOpen)(const wchar_t *id);  /* 1 while the menu is showing this tab */
    void (*Close)(void);
    /* version 2 (Hearth 0.9+; check api->size): a full-screen panel - a map, say.
       It isn't listed in the F10 menu: Open(id) shows it filling the window, with
       its title and a close button; Esc or Close() closes it. Drawn like a panel. */
    int  (*RegisterScreen)(const wchar_t *id, const wchar_t *title, HearthPanelDrawFn draw, void *user); /* > 0 = ok */
    /* version 3 (Hearth 0.9.29+; check api->size): a screen with a look of its own - smaller than the
       window, see-through (see HearthScreenStyle). style NULL = as RegisterScreen.
       version 4 (Hearth 0.9.31+): HEARTH_SCREEN_LOCKED and HEARTH_SCREEN_NO_FRAME work (older loaders ignore them). */
    int  (*RegisterScreenEx)(const wchar_t *id, const wchar_t *title, HearthPanelDrawFn draw, void *user, const HearthScreenStyle *style);
} HearthPanelApiV1;

/* ---- Hearth Address Library (HearthGetAddressApi(1)) - Hearth 0.9.12+ ----------
 * Game things by name instead of fixed numbers, inspired by Skyrim's Address
 * Library for SKSE: "fn.FadeTo", "var.FadeObject", "slot.TCharCreation.Draw".
 * Hearth keeps a table per game version (HearthLoader\AddressLibrary) and, on a
 * version it doesn't know, finds each name again from its recipe. Get returns
 * NULL for a name not known in this version (and the log says whether it's a
 * typo or a real miss): switch off just the feature that needs it.
 *   Add: bring your own recipe (name, where it is on 0.9.5.2, how to find it):
 *     "class TCharCreation" | "slot TCharCreation 0x190" |
 *     "pattern 48 8B 05 ?? ?? ?? ?? @0 [call | rip <dispoff> <len>]"   */
typedef struct {
    uint32_t size, version;
    void *(*Get)(const char *name);
    int (*Need)(const char *const *names, void **out, int n, const wchar_t *feature);   /* 1 = all found */
    const wchar_t *(*Version)(void);      /* "EX-<image size>-<code crc>" */
    int (*Status)(void);                  /* 1 verified table, 2 earlier generated, 3 made now (both unverified) */
    int (*Add)(const char *name, uint32_t hint, const char *how);
} HearthAddressApiV1;

/* ---- finding the loader ----------------------------------------------------
 *   HMODULE h = GetModuleHandleW(L"HearthCore.dll");
 *   const HearthSettingsApiV1 *api = ((const HearthSettingsApiV1 *(*)(uint32_t))
 *       GetProcAddress(h, "HearthGetSettingsApi"))(1);
 * Also: HearthGetHooksApi, HearthGetCameraHookHost, HearthGetCallHookApi, HearthGetNotifyApi, HearthGetPanelApi, HearthGetAddressApi,
 * HearthGetPatchApi (0.9.31+). Each returns NULL for an unknown version. */
typedef const void *(*HearthGetApiFn)(uint32_t version);
