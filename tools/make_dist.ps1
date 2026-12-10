# Builds the playable release: the game folder from the installed copy plus our Window.dll, launcher, settings and
# readme.
# Usage: powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1 [-Src "path\to\the installed game"]
# Writes dist\Harry Potter\ and dist\HarryPotter-Revived.zip. Needs Python 3, 7-Zip and Visual Studio 2022 (C++).
param([string]$Src = "")
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root "dist"
$game = Join-Path $dist "Harry Potter"
$zip = Join-Path $dist "HarryPotter-Revived.zip"
$sevenZip = "$env:ProgramFiles\7-Zip\7z.exe"
if (-not (Test-Path $sevenZip)) { throw "7-Zip not found: $sevenZip" }

& (Join-Path $root "build.bat")
if ($LASTEXITCODE) { throw "build failed" }

Remove-Item $dist -Recurse -Force -ErrorAction SilentlyContinue
$srcArgs = @()
if ($Src) { $srcArgs += "--src", $Src }
python (Join-Path $root "tools\build.py") @srcArgs --out $game --port
if ($LASTEXITCODE) { throw "tools\build.py failed" }
foreach ($f in "HarryPotter.exe", "HPRevived.ini", "README-Revived.txt", "System\Window.dll", "System\WindowHP.dll",
               "System\HP.exe", "Help\splashint.bmp", "Help\splashita.bmp", "Sounds\AllDialog.uax",
               "Sounds\AllDialog.ita_uax") {
    if (-not (Test-Path (Join-Path $game $f))) { throw "$f missing from $game" }
}
# Nothing of anyone's play: the folder is made from the installed files only, but check (saves, logs, the engine's
# settings, the test settings).
$personal = Get-ChildItem $game -Recurse -File | Where-Object {
    $_.Extension -match '^\.(usa|log)$' -or $_.Name -match '^(HP|User|HPTest|UserTest|Running)\.ini$' }
if ($personal) { throw "not for the release: $($personal.FullName -join ', ')" }

& $sevenZip a -tzip -mx=7 $zip $game | Out-Null
if ($LASTEXITCODE) { throw "zip failed" }
Write-Output "$zip ($([math]::Round((Get-Item $zip).Length / 1MB, 1)) MB)"
