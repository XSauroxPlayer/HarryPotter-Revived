# Background test run of game\System\HP.exe: a framed window behind the others that is never activated, no sound,
# the real mouse and keyboard unused (wrapper/src/test.c), so the PC stays usable. The engine uses its own test
# settings (System\HPTest.ini and UserTest.ini, through the command line's INI= and USERINI=), so the player's
# HP.ini is never touched; -Fresh starts them again from Default.ini. The port saves the picture it shows every
# -Frames seconds in scratch\frames; a contact sheet goes to scratch\sheet.png. Prints the end of the run, any crash,
# the port's and the engine's log, and checks that nothing was written to the registry.
# Usage: pwsh -File tools/run_test.ps1 [-Seconds 40] [-Frames 3] [-Events "10:key:esc 15:click:320,240"] [-Level 2]
#        [-Map Lev_Tut1] [-Set "display.stretch=1 game.language=it"] [-Grep regex] [-Fresh] [-Args "-log"] [-GameDir dist\x]
# -Events: <s>:click:<x>,<y> | <s>:rclick:<x>,<y> | <s>:move:<x>,<y> | <s>:key:<name>[:<ms>] | <s>:down:<name> |
#          <s>:up:<name> | <s>:type:<text>   (x, y in the game's pixels)
# -Set: "section.key=value ..." written to HPRevived.ini for this run only (restored afterwards).
# -EngineSet: "Section.Key=value ..." written to the engine's test settings (System\HPTest.ini), e.g.
#   "WinDrv.WindowsClient.WindowedViewportX=1920 WinDrv.WindowsClient.WindowedViewportY=1080".
# -Fullscreen: the game in full screen (FullscreenViewportX/Y), its window over the monitor but still behind the
#   others and never activated; the frames are then what the monitor would show.
# -Launcher: start the game with HarryPotter.exe (which starts System\HP.exe) instead of HP.exe itself.
param([int]$Seconds = 40, [double]$Frames = 3, [string]$Events = "", [int]$Level = 2, [string]$Set = "",
      [string]$Grep = "", [switch]$Fresh, [switch]$Fullscreen, [string]$EngineSet = "", [string]$Args = "", [string]$Map = "", [string]$GameDir = "", [int]$EngineLogLines = 60,
      [switch]$Launcher)
$root = Split-Path -Parent $PSScriptRoot
$game = if ($GameDir) { (Resolve-Path $GameDir).Path } else { Join-Path $root "game" }
$sys = Join-Path $game "System"
$exe = Join-Path $sys "HP.exe"
$ini = Join-Path $game "HPRevived.ini"
$log = Join-Path $sys "HPRevived.log"
$frameDir = Join-Path $root "scratch\frames"
if (Get-Process HP -ErrorAction SilentlyContinue) { "HP.exe is already running (the user may be playing): not starting"; exit 1 }

$saved = if (Test-Path $ini) { Get-Content $ini -Raw } else { $null }
if ($Set) {
    Add-Type -Namespace W -Name P -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool WritePrivateProfileString(string s, string k, string v, string f);'
    foreach ($kv in ($Set -split " " | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        $sec, $key = $k -split "\.", 2
        [W.P]::WritePrivateProfileString($sec, $key, $v, $ini) | Out-Null
    }
}
if ($Fresh) { Remove-Item (Join-Path $sys "HPTest.ini"), (Join-Path $sys "UserTest.ini") -ErrorAction SilentlyContinue }
if ($EngineSet) {   # "Section.Key=value ..." (the last dot splits section and key) written to HPTest.ini
    Add-Type -Namespace W2 -Name P -MemberDefinition '[DllImport("kernel32.dll", CharSet=CharSet.Unicode)] public static extern bool WritePrivateProfileString(string s, string k, string v, string f);'
    $testIni = Join-Path $sys "HPTest.ini"
    if (-not (Test-Path $testIni)) { Copy-Item (Join-Path $sys "Default.ini") $testIni }
    foreach ($kv in ($EngineSet -split " " | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        $i = $k.LastIndexOf(".")
        [W2.P]::WritePrivateProfileString($k.Substring(0, $i), $k.Substring($i + 1), $v, $testIni) | Out-Null
    }
}
# A killed run leaves Running.ini: the next start would show the engine's safe-mode wizard
Remove-Item (Join-Path $sys "Running.ini") -ErrorAction SilentlyContinue
$diKey = "HKCU\System\CurrentControlSet\Control\MediaProperties\PrivateProperties\DirectInput"
$regBefore = (reg.exe query $diKey /s 2>$null | Select-String -SimpleMatch "HP.EXE").Count

$env:HP_TEST = "1"
$env:HP_TEST_FULLSCREEN = if ($Fullscreen) { "1" } else { "0" }
$env:HP_INPUT = $Events
$env:HP_LOG_LEVEL = $Level
$env:HP_FRAMES = $Frames
$env:HP_FRAMES_DIR = $frameDir
Remove-Item $frameDir -Recurse -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $frameDir | Out-Null
$t0 = Get-Date
$gameArgs = "$Map INI=HPTest.ini USERINI=UserTest.ini $Args".Trim()
if ($Launcher) {
    $l = Start-Process -FilePath (Join-Path $game "HarryPotter.exe") -WorkingDirectory $game -ArgumentList $gameArgs -PassThru
    $l.WaitForExit(10000) | Out-Null
    "launcher exited with code $($l.ExitCode)"
    $p = Get-Process HP -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { "HP.exe was not started"; exit 1 }
} else {
    $p = Start-Process -FilePath $exe -WorkingDirectory $sys -ArgumentList $gameArgs -PassThru
}
if (-not $p.WaitForExit($Seconds * 1000)) {
    $p.Refresh(); "game still running after $Seconds s ({0:n1} s of CPU): closing it" -f $p.TotalProcessorTime.TotalSeconds
    Stop-Process -Id $p.Id -Force
} else { "game exited after {0:n1} s with code 0x{1:X8}" -f ((Get-Date) - $t0).TotalSeconds, $p.ExitCode }
Start-Sleep -Seconds 1
# The killed game leaves Running.ini: the player's next start would show the engine's safe-mode wizard
Remove-Item (Join-Path $sys "Running.ini") -ErrorAction SilentlyContinue
if ($null -ne $saved) { Set-Content -Path $ini -Value $saved -NoNewline }

Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Id = 1000; StartTime = $t0 } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'HP.exe' } | ForEach-Object { "CRASH: " + (($_.Message -split "`n")[0..6] -join " | ") }
python (Join-Path $PSScriptRoot "sheet.py") $frameDir (Join-Path $root "scratch\sheet.png")

"---- registry"
$written = $false
foreach ($k in @("HKCU\Software\Aureal", "HKCU\Software\KnowWonder", "HKLM\Software\WOW6432Node\Electronic Arts\Harry Potter")) {
    if (reg.exe query $k 2>$null) { "PRESENT: $k"; $written = $true }
}
$regAfter = (reg.exe query $diKey /s 2>$null | Select-String -SimpleMatch "HP.EXE").Count
if ($regAfter -gt $regBefore) { "WRITTEN: DirectInput's MediaProperties entry for HP.EXE"; $written = $true }
if (Test-Path (Join-Path ([Environment]::GetFolderPath("MyDocuments")) "Harry Potter")) { "WRITTEN: Documents\Harry Potter"; $written = $true }
if (-not $written) { "nothing written" }

if (Test-Path $log) {
    "---- HPRevived.log"
    $lines = Get-Content $log
    if ($Grep) { $lines = $lines | Select-String $Grep }
    $lines | Select-Object -First 200
}
$elog = Join-Path $sys "HP.log"
if (Test-Path $elog) {
    "---- HP.log (last $EngineLogLines lines)"
    Get-Content $elog | Select-Object -Last $EngineLogLines
}
