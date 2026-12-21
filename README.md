# Exanima-EnhancedGraphicalSettings

An expanded graphics and rendering configuration menu for Exanima, powered by Hearth Loader.

Enhanced Graphics Settings gives you greater control over how Exanima renders its world. Adjust visibility, draw distance, fog, post-processing and texture quality directly from the in-game mod settings menu. It also includes fixes for native rendering limits that can be reached in complex environments.

The mod is particularly useful with first-person or free camera mods, where the original top-down visibility rules can hide parts of the environment or generate unwanted artifacts.

## Requirements
* Exanima 0.9.5.2g (64-bit), supported executable fingerprint EX-00602000-F12F27F3.
* [Hearth Loader](https://github.com/cmfyanon12/Hearth_Loader) 0.9.32 or compatible newer version. Tested with 0.9.33.

## Installation
* Install Hearth Loader and close Exanima.
* Extract the mod archive.
* Copy the files from [b]HearthLoader/Mods[/b] into the equivalent folder inside your Exanima installation.
* Launch Exanima and open Hearth Loader's settings menu (F10 by default).
* Select Enhanced Graphics Settings, adjust the options and click Apply.

Restart the game after changing texture resolution or anisotropic filtering so existing textures are reloaded.

## Updating
Close the game, replace the mod DLL and .hearth.ini manifest with the files from the new version, then restart. Existing mod settings are retained.

## Compatibility and performance
Graphics modifications that independently change native culling, fog or render hooks may conflict.

The original top-down camera can still be used. Extended visibility is optional. Direct Frustum Ultra, higher-resolution textures and longer draw distances can increase graphics workload and provoke crashes, so choose the settings that suit your hardware or lower this mod's settings if you experience stuttering or crashes.

## Uninstallation
Close Exanima and remove HearthEnhancedGraphics.dll and HearthEnhancedGraphics.hearth.ini from the HearthLoader/Mods folder.
