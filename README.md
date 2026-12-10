# Harry Potter and the Philosopher's Stone Revived

*[Leggi in italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![Hogwarts' entrance hall at 1720x720, drawn at 3440x1440](docs/screenshot.png)

**Harry Potter and the Philosopher's Stone** (KnowWonder / Electronic Arts, 2001), the PC game on Unreal Engine 1,
now runs on Windows 10 and 11 from a folder, at high and widescreen resolutions, in Italian and English.

The game draws through Direct3D 7 (DirectDraw 7). This project gives it a new `Window.dll`: it forwards the
engine's window functions to the original DLL and carries DirectDraw and Direct3D 7 written on top of Direct3D 9, so
the game draws at any size with today's graphics cards. The game's own files stay unchanged; Windows loads the DLL
with them, so the game starts as always.

## Play

1. Download `HarryPotter-Revived.zip` from the [Releases](../../releases) page and extract it.
2. Run `Harry Potter\HarryPotter.exe`, choose the language (Italian or English) and full screen or window, and
   press Play.

No installation, no CD, no administrator rights, and nothing is written to the registry. Saves, settings and the
logs stay in the game's folder.

## What it fixes

- **No installation.** The game is the folder its installer made, without the copy protection's driver (which
  Windows 10 and 11 no longer load), with the English and the Italian texts and voices beside each other.
- **Graphics.** The new renderer implements what the engine's Direct3D driver uses of DirectDraw and Direct3D 7 and
  draws it with Direct3D 9. The engine no longer starts a second copy of itself at every start to test the card.
- **Resolutions.** The options offer the usual modes up to the monitor's and the monitor's own shape at several
  heights. In full screen the 3D is drawn at the monitor's resolution whatever the game's mode: the game's mode
  only decides how big texts, menus and HUD are. The first start picks the monitor's shape at about 720 lines, so
  the texts stay readable on big monitors.
- **Wide screens.** The 3D view shows more at the sides instead of cutting the top and bottom (Hor+); the menus
  keep their 4:3 shape in the middle instead of losing their bottom; the HUD and subtitles use the whole width.
- **Game speed.** The engine has no frame limit and its time runs ahead of the real one at today's frame rates
  (240 a second on a 240 Hz monitor), so Dumbledore's lines were cut before their end: the port holds the game to
  60 frames a second.
- **Brightness.** The brightness slider works again (the original changed the monitor's gamma in full screen).
- **See-through textures.** Harry's and Dumbledore's glasses, and the other masked skins, are no longer opaque
  (the engine's precaching uploaded them without their mask).
- **Full screen.** A borderless window over the monitor, without changing the screen mode; Alt+Tab works. The
  picture keeps its shape. It can also run in a window.
- **Registry.** DirectInput is off (the engine reads mouse and keyboard from window messages), so Windows does not
  record the game in the registry.
- **Language.** `language=` picks the texts and the voices; `auto` follows Windows.

## Settings

`HPRevived.ini`, beside `HarryPotter.exe` (open it with Notepad):

| Section | Key | Values (default first) | Effect |
| --- | --- | --- | --- |
| `[game]` | `language` | `auto`, `it`, `en` | texts and voices; auto = Italian on an Italian Windows, else English |
| `[display]` | `mode` | `fullscreen`, `window` | fullscreen is a borderless window over the monitor |
| `[display]` | `stretch` | `0`, `1` | 1 = fill the screen instead of keeping the picture's shape |
| `[display]` | `vsync` | `1`, `0` | wait for the monitor's refresh |
| `[display]` | `max_fps` | `60`, `0`, any number | frames a second at most; faster, the game's time runs ahead and the dialogue lines are cut (0 = no limit) |
| `[display]` | `widescreen_fov` | `1`, `0` | 0 = the original's field of view (cuts the top and bottom on wide screens) |
| `[display]` | `menus_4_3` | `1`, `0` | 0 = menus as wide as the screen (their bottom is cut) |
| `[display]` | `render_scale` | `0`, `1`..`4` | 0 = 3D at the monitor's resolution; 1 = at the game's, as the original; 2-4 = that factor |
| `[launcher]` | `ask` | `1`, `0` | 0 = `HarryPotter.exe` starts the game without asking (hold Shift to be asked again) |
| `[port]` | `log` | `1`, `0`, `2` | `System\HPRevived.log`: 0 nothing, 1 start-up and problems, 2 everything |

The resolution, colour depth and brightness are the game's own settings: Options. The engine's own settings are in
`System\HP.ini` and `System\User.ini` (made at the first start).

## Building

You need Python 3 (with `capstone` only for `tools\disasm.py`), 7-Zip and Visual Studio 2022 with C++. The game is
not in this repository: `tools\build.py` reads an installed copy of the Italian release (`System\HP.exe` MD5
`f2a4ba6173a0bdc1907b132be30784da`), which holds the English and the Italian texts and voices.

```
powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1 -Src "path\to\the\installed\game"
```

It runs `build.bat` (the DLL and the launcher) and `tools\build.py` (the game folder, from the installed files
only), then writes `dist\Harry Potter\` and `dist\HarryPotter-Revived.zip`. It stops if the folder holds a save, a
log or settings of someone's play. For development, `python tools\build.py --src "path\to\the\game" --port` makes
`game\` and `build.bat` puts the DLL and the launcher there.

| Path | Content |
| --- | --- |
| `wrapper\src\` | the sources of `Window.dll` (C): `dd7_ddraw.c` / `dd7_device.c` DirectDraw and Direct3D 7, `gpu9.c` Direct3D 9 (and the brightness pass), `game.c` window, modes and mouse, `widescreen.c` field of view and 4:3 menus, `config.c` the engine's settings, `main.c` hooks, `test.c` background tests |
| `wrapper\src\window.def` | the original `Window.dll`'s exports, forwarded to `WindowHP.dll` |
| `wrapper\HPRevived.ini` | the default settings |
| `launcher\` | `HarryPotter.exe`: asks the language and the display mode (written to `HPRevived.ini`), then starts `System\HP.exe` |
| `tools\` | `build.py`, `make_dist.ps1`, `run_test.ps1` (automatic tests), `disasm.py`, `upkg.py` (Unreal packages: textures, scripts), Ghidra export script `ghidra\` |
| `NOTES.md` | how the game and the port work, and the findings behind each fix |

## Testing

`tools\run_test.ps1` starts the game, sends input at given seconds, saves the renderer's frames, closes it and
prints what happened, including a registry check. A test stays in the background, so the computer stays usable:
the game's window is never activated and stays behind the others, the game is silent, and the input reaches the
game as window messages. The engine uses its own test settings (`System\HPTest.ini`), so the player's are never
touched. The first level in full screen at 1720x720:

```
pwsh -File tools/run_test.ps1 -Seconds 40 -Fullscreen -Map Lev_Tut1 -EngineSet "WinDrv.WindowsClient.FullscreenViewportX=1720 WinDrv.WindowsClient.FullscreenViewportY=720"
```

Environment variables read by `Window.dll`:

| Variable | Effect |
| --- | --- |
| `HP_TEST=1` | the background test mode described above (`HP_TEST_FULLSCREEN=1`: in full screen) |
| `HP_INPUT=events` | the test's input (the `-Events` syntax) |
| `HP_LOG_LEVEL=n` | log level, replaces `[port] log` (3 also logs every file opened) |
| `HP_FRAMES=s`, `HP_FRAMES_DIR=folder` | save the picture the game shows every s seconds |
| `HP_TRACE_AT=ms` | log every draw of the frame after that time (`HP_TRACE_IDS=1`: with the textures' ids) |

## License

The code in this repository is under the [MIT license](LICENSE). Harry Potter and the Philosopher's Stone and its
data belong to their rights holders.

## Support

This project is free. If you find it useful, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
