# Copies the GTA Art Deco fonts from your own extracted research folder into
# ViceEditor's Fonts folder, so the editor uses the game's typeface.
# The fonts are Rockstar's: for your own use only, never redistribute them.
#
#   .\install_fonts.ps1 -PluginDir "C:\path\to\VISE\plugins"
param(
  [Parameter(Mandatory = $true)][string]$PluginDir,
  [string]$Source = (Join-Path $PSScriptRoot '..\..\docs\ui-design-system\assets\fonts')
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Source)) { throw "Font folder not found: $Source" }
$dest = Join-Path $PluginDir 'ViceEditor\Fonts'
New-Item -ItemType Directory -Force -Path $dest | Out-Null
$fonts = Get-ChildItem -Path $Source -Filter 'gta_art_deco*.ttf'
if (-not $fonts) { throw "No gta_art_deco*.ttf files in $Source" }
foreach ($f in $fonts) {
  Copy-Item -LiteralPath $f.FullName -Destination $dest -Force
  Write-Output "copied $($f.Name)"
}
Write-Output "Fonts installed to $dest"
