# Exanima-EnhancedGraphicalSettings

An expanded graphics and rendering configuration menu for Exanima, powered by Hearth Loader.

Enhanced Graphics Settings gives you greater control over how Exanima renders its world. Adjust visibility, draw distance, terrain streaming, fog, outdoor skies, indoor ambient light, post-processing and texture quality directly from the in-game mod settings menu. It also includes fixes for native rendering limits that can be reached in complex environments.

The mod is particularly useful with first-person or free camera mods, where the original top-down visibility rules can hide parts of the environment or generate unwanted artifacts.

**Hide room veil** hides room masks in Hearth First Person and restores them in top-down view. It supports the verified First Person 1.3.1, 1.3.2 and 1.3.4 builds. Later builds can use the feature automatically when the mod verifies the camera and perspective fields in the installed DLL. If that layout changes, native room masks remain active.

## Requirements
* Exanima 0.9.5.2g (64-bit), supported executable fingerprint EX-00602000-F12F27F3.
* [Hearth Loader](https://github.com/cmfyanon12/Hearth_Loader) 0.9.32 or compatible newer version. Tested with 0.9.33.

## Installation
* Install Hearth Loader and close Exanima.
* Extract the mod archive.
* Copy the files from `HearthLoader/Mods` into the equivalent folder inside your Exanima installation.
* Launch Exanima and open Hearth Loader's settings menu (F10 by default).
* Select Enhanced Graphics Settings, adjust the options and click Apply.

Restart the game after changing texture resolution, anisotropic filtering or terrain streaming settings.

## Indoor ambient light (0.7.2)

Open the **Ambient Light** section and enable **Ambient Light** to add diffuse fill in interiors. The switch defaults to **Off**, the color defaults to white (255 per channel), and **Ambient Strength** defaults to **10**. Color and strength range from 0 to 255. A strength of 0 disables the fill.

Changes apply immediately with any culling mode. The fill is suspended in native outdoor environments and resumes indoors. Previously saved settings are retained when updating.

## Procedural sky (0.7.0)

The **Sky** section enables a procedural sky for native outdoor environments. The sun follows the game's light direction and color, and clouds respond to the game's cloudiness, wind and rain. **Match outdoor fog to horizon** uses the procedural horizon color when the mod's radial fog is active. Both settings are enabled by default and can be changed during gameplay.

## Terrain streaming (0.6.3)

Exanima uses a dedicated terrain renderer with separate resource pools and a horizontal streaming radius. The new **Terrain** section automatically sizes these pools and the candidate list for the selected radius.

| Setting | Default | Description |
| --- | --- | --- |
| Enhanced terrain streaming | On | Automatically sizes the terrain resource pools. Turn off to restore the original terrain limits. |
| Terrain radius (m) | -1 | Automatic uses culling distance plus 6 m, capped at 100 m. A value of 0 keeps the native 44.4 m radius with expanded pools. Values from 1 to 100 specify a manual radius. |

With the default 40 m culling distance, automatic mode selects a 46 m radius, 37 high-detail resource slots, 225 low-detail resource slots and 262 candidates. The original high-detail radius remains 15 m. If culling distance is set to 0, automatic uses 40 m as its baseline.

Apply changes and restart Exanima, including after changing culling distance while the terrain radius is automatic. Expanded pools can increase VRAM usage and loading time. The terrain settings are experimental and their visual results and performance still require in-game validation.

See the [changelog](CHANGELOG.md) for version history.

## Updating
Close the game, replace the mod DLL and .hearth.ini manifest with the files from the new version, then restart. Existing mod settings are retained.

## Compatibility and performance
Graphics modifications that independently change native culling, fog or render hooks may conflict.

The original top-down camera can still be used. Extended visibility is optional. Direct Frustum Ultra, higher-resolution textures, larger terrain pools and longer draw distances can increase graphics workload and provoke crashes, so choose the settings that suit your hardware or lower this mod's settings if you experience stuttering or crashes.

## Uninstallation
Close Exanima and remove HearthEnhancedGraphics.dll and HearthEnhancedGraphics.hearth.ini from the HearthLoader/Mods folder.
