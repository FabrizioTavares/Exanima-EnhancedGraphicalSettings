# What's New in Enhanced Graphics Settings

## 0.7.3 — First Person compatibility hotfix

- Restores **Hide room veil** with Hearth First Person 1.3.4.
- Detects the camera and perspective fields in compatible future builds even when their addresses move. Builds with an unrecognized layout retain native room masks.
- Room masks return when switching back to top-down view.

## 0.7.2 — Indoor ambient light

- Adds an **Ambient Light** section with an on/off switch, RGB controls and strength, all on a 0–255 scale where applicable. The switch defaults to Off. The starting color is white and the starting strength is 10.
- Adds diffuse fill to the native ambient lighting term, including surfaces with no existing indirect light. Applies in the main gameplay view with any culling mode and updates without restarting.
- Suspends the fill in native outdoor environments and preserves the existing sky, radial fog and lighting settings.
- Displays a single header for each of the **Terrain**, **Sky** and **Ambient Light** sections in Hearth.

## 0.7.1 — Procedural sky OpenGL lifecycle fix

- Explicitly deletes the sky shader program and vertex array in their owning OpenGL context when returning indoors, disabling the sky, or shutting down the renderer.
- Hooks the native renderer shutdown before `wglMakeCurrent(NULL, NULL)` and `wglDeleteContext`, with GPU command completion before context destruction.
- Recreates sky resources on demand when entering another outdoor scene. The sky is enabled only when both its drawing and shutdown hooks are available.
- Addresses a missing cleanup path identified after an NVIDIA driver crash on game exit. Lifecycle tests passed on NVIDIA OpenGL 4.6. In-game exit validation is pending.

## 0.7.0 — Procedural outdoor sky (experimental)

- Adds a **Sky** section with procedural sky rendering and an automatic outdoor radial-fog color override.
- Detects the native outdoor environment flag and validates the primary gameplay perspective viewport before drawing.
- Uses the game's sunlight direction and color, ambient palette, cloudiness, wind and current rain intensity to render a sky, sun and drifting clouds. No custom skybox textures are required.
- The sky follows the actual per-pass camera rotation and projection and has no geometric distance limit.
- The outdoor fog override matches the procedural horizon color while retaining the configured fog distances and indoor colors.
- Both options are enabled by default and can be toggled while playing. Compiled and tested on an NVIDIA OpenGL 4.6 context, including depth preservation and state restoration. In-game arena validation is pending.

## 0.6.3 — Automatic terrain streaming

- Adds a dedicated **Terrain** section in the Enhanced Graphics Settings page.
- Enabled by default, with **Terrain radius (m)** set to -1 (culling distance plus 6 m). The normal 40 m culling setting gives a 46 m terrain radius. If culling distance is 0, automatic uses 40 m as its baseline.
- Automatically sizes high- and low-detail pools and the terrain candidate list for the selected radius. The high-detail distance stays at the original 15 m.
- Set radius to 0 for the stock 44.4 m radius with expanded pools, or 1–100 for a manual radius. Automatic is capped at 100 m in this experimental version. Disable enhanced terrain streaming for all stock terrain settings.
- Changes to the terrain settings or automatic culling distance require a game restart. Visual validation and performance measurements are pending.

## 0.6.2 — Experimental terrain streaming

- Adds **Terrain streaming (restart)** with three profiles: Vanilla, 44 m – Expanded pool, and 60 m – Extended range.
- Increases the dedicated terrain resource pool from 64 to 189 or 341 slots. The 60 m profile also increases the candidate-list allocation and its limit from 189 to 384.
- Preserves the native high-detail terrain radius and uses the original terrain loading, prioritization and rendering path.
- Logs resource availability and the count of main-view terrain candidates rejected by the terrain renderer.
- Vanilla is the default. The new profiles require a game restart and may increase VRAM use, loading time and CPU/GPU work. Their visual effect is pending in-game validation.

## 0.6.1 — Automatic room veils

- **Hide Room Veil** now automatically hides generated room masks when Hearth First Person is active and restores vanilla masks when returning to top-down view.
- Turning the option off retains vanilla masks in every camera mode.
- Supports Hearth First Person 1.3.1 and 1.3.2. If First Person is absent or the installed build is unrecognized, vanilla masks are rendered.
- Works on the fly, including the room-mask fade pass, and requires no new settings.

## 0.6.0 — Renderer limit fixes

- Expands the indirect-lighting quad index table to 6,144 indices, matching the native 4,096-vertex scratch capacity. The native GI grid's 65 generated quads are checked before submission to OpenGL.
- Fixes the observed out-of-bounds index read when the 64 active GI cells follow the reserved initial quad.
- Checks the fixed 12-light GI arrays before the native routine can write to them. Logs invalid inputs and skips the affected GI update as a last resort.
- Uses the actual glDrawElementsInstanced resolver and requires no change to existing settings.

## 0.5.1 — First-person black screen fix

- Fixed an issue where the entire scene could turn black when looking down in sunken areas or beneath large structures while using enhanced culling.
- Improved room visibility checks for viewpoints outside the engine's nominal room height range. Individual objects are still culled using their regular bounds.
- Verified the fix in-game at the original reproduction location, including when looking directly down.

## 0.5.0 — Enhanced texture quality

Added two optional settings to the F10 menu.

- **Full Texture Resolution** loads the highest available mipmap for each resource texture, bypassing the engine's per-texture resolution reduction while respecting GPU texture-size limits. Some stock textures previously loaded at half their original width and height, even at maximum Texture Detail.
- **Max Anisotropic Filtering** applies up to 16× anisotropic filtering to eligible 2D textures, improving the clarity of floors, walls and other surfaces viewed at steep angles.

Both options are disabled by default and require restarting the game after changing them. Full texture resolution may increase VRAM usage.

Version 0.6.1 includes the renderer limit fixes from 0.6.0 and retains existing Enhanced Graphics Settings preferences when upgrading.
