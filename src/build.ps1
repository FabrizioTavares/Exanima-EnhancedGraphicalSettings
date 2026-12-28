param([string]$Compiler = 'x86_64-w64-mingw32-clang')
$ErrorActionPreference = 'Stop'
$destination = Join-Path $PSScriptRoot '../HearthLoader/Mods/HearthEnhancedGraphics.dll'
& $Compiler -std=c11 -O2 -Wall -Wextra -Werror -shared -o $destination (Join-Path $PSScriptRoot 'EnhancedGraphicsSettings.c') (Join-Path $PSScriptRoot 'renderer_limits.c') (Join-Path $PSScriptRoot 'procedural_sky.c') -lopengl32
if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $LASTEXITCODE" }
