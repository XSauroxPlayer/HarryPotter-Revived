# Harry Potter e la Pietra Filosofale (KnowWonder / EA, 2001): notes for the port

## The game

- Unreal Engine 1, build 433 (HP's own branch, Oct 2001). The source is an installed copy of the Italian release:
  `System\` (HP.exe, the engine's DLLs, packages `*.u`, texts `*.int` English and `*.ita` Italian), `Maps`,
  `Textures`, `Sounds` (`AllDialog.uax` English voices, `AllDialog.ita_uax` Italian), `Music`, `Help` (splash
  pictures), `save` (level snapshots `SGS *.bmp`), SafeDisc's `drvmgt.dll` / `secdrv.sys` (not needed: left out).
- `System\HP.exe`: 266240 bytes, MD5 `f2a4ba6173a0bdc1907b132be30784da`. Engine DLLs dated 2001-10-19/22
  (Engine.dll MD5 `a1544bf76ff2387a9bddee65cce401f9`, D3DDrv.dll `d61d8b1e2238f4842396384daff3f014`).
- Saves: `[URL] SaveExt=usa`, `SavePath=../Save` (the game folder's `Save`).

## Decompilation

Ghidra headless (`tools/ghidra/ExportDecomp.java`) → `decomp/<module>/all.c`, `functions.tsv`, `strings.tsv` for HP,
Core, Engine, Render, D3DDrv, WinDrv, Galaxy. `tools/disasm.py [--bin X.dll] ADDR N` (Capstone).
UnrealScript sources are inside the packages (TextBuffer "ScriptText"): `tools/upkg.py <pkg> --scripts <dir>` →
`decomp/scripts/<pkg>/*.uc`. There is no ucc.exe: scripts cannot be recompiled, so script behaviour is changed
from native code.

All the engine DLLs are built with incremental linking: every export is a 5-byte `E9 rel32` thunk. Redirecting the
thunk catches every call, also the ones from inside the same DLL (`widescreen.c`, `redirect_thunk`).

## How the port loads

- HP.exe imports `Window.dll` (the engine's window/UI helpers). The port's `Window.dll` forwards every export
  (`wrapper/src/window.def`, made by `tools/gen_window_def.py`) to the original, renamed `WindowHP.dll`.
- At load it hooks the imports of the modules in `System\` (IAT): `DirectDrawCreateEx` (the port's DirectDraw 7 /
  Direct3D 7 on Direct3D 9Ex), window creation and placement, cursor position, and `GetCommandLineW` (adds
  `-nodetect`: without it every start runs a second HP.exe with `testrendev=D3DDrv.D3DRenderDevice` and waits).
- `config.c` writes the engine's settings before WinMain reads them: renderer D3DDrv (the defaults name Glide and
  the software renderer), the card ids HP.exe checks to choose the renderer (FUN_10901950: a card listed as
  "Softwareonly" or with < 4 MB gets the software renderer), `MaxRes` of the options menu (the card's topRes),
  `UseDirectInput=False` (Windows' DirectInput records every program that uses it in the registry), `UsePrecache=False`,
  the language, and on the first start the resolution and 32-bit colour.
- Language: Core's `appInit` reads `[Engine.Engine] Language` from `Default.ini` (a second config cache) and
  writes it over HP.ini's, so config.c writes both. HP.exe shows `Help\Splash<Language>.bmp` at the start and
  asserts if it is missing: the Italian copy has only `splashita.bmp`; `build.py` adds `splashint.bmp` (a copy of
  `Splash0.bmp`, the same logo).

## Rendering

- D3DDrv uses DirectDraw 7 + Direct3D 7 (HAL), z-buffer, multitexture, 16 or 32 bit; textures 8-bit palettized
  converted by the driver (FUN_10002490 in the 32-bit path: PF_Masked makes palette[0] transparent).
- Full screen is a borderless window over the monitor with the desktop mode kept; the game's mode decides the size
  of the canvas (texts, HUD, menus), and the render target and depth buffer are drawn k times larger
  (k = monitor / mode, `gpu_set_render_scale`): pre-transformed vertices are scaled.
- The swap chain is monitor-sized from the start and the picture is presented as a sub-rectangle: a `ResetEx` when
  the window grows lost the device's render target, depth buffer and states (the 3D was black in full screen, the
  HUD still drawn).
- `UD3DRenderDevice::ReadPixels` (save snapshots, screenshots) locks the primary: the lock returns a copy of the
  render target's picture (it used to point into desktop-sized memory with an offscreen rectangle: crash at
  3440x1440).
- Opaque glasses: D3DDrv caches a texture by CacheID only, and the precache pass uploads mesh skins without the
  polygons' PF_Masked, so the masked colour stayed opaque (skdumbledoreTex3: palette index 0 on 5407/8192 texels).
  `UsePrecache=False`: every texture is uploaded the first time it is drawn, with its flags.
- Brightness: D3DDrv sets the gamma ramp through `IDirectDrawGammaControl` on the primary, only when the caps have
  DDCAPS2_PRIMARYGAMMA ("Gamma control not available" otherwise). Direct3D 9 sets gamma only in exclusive full
  screen, so the ramp is applied as a pixel-shader pass (256x1 lookup texture) when the picture is presented.

## Wide screens

- FOV: `FSceneNode::ComputeRenderSize` computes `Proj.Z = FX/2 / tan(FovAngle/2)`: 90 degrees across whatever the
  shape, so a wide picture loses its top and bottom. The thunks of ComputeRenderSize and
  `APlayerPawn::execScreenToWorld` widen the actor's FovAngle for the call (Hor+, `2·atan(tan(fov/2)·(w/h)/(4/3))`),
  so picking and the picture agree. Offsets: FSceneNode.Viewport 0x00, X 0xa8, Y 0xac; UViewport.Actor 0x30,
  SizeX 0x70, SizeY 0x74; AActor.FovAngle 0x370.
- Menus: UWindow (HPMenu.HPConsole, FEBook) lays out on 640x480 and sets `root.SetScale(root.RealWidth/640)`: on a
  wider canvas the bottom is cut (menu items, the quit dialog). The gameplay HUD (HPHud, baseHud) is anchored to the
  canvas' edges and is fine. `UGameEngine::Draw` sends the console its PostRender event via `FindFunctionChecked`
  (imported from Core) and the virtual `UObject::ProcessEvent` (Core thunk). During that event the canvas'
  OrgX/ClipX/SizeX (UCanvas 0x34/0x3c/0x60, as `UCanvas::Update` writes them) are set to a 4:3 box in the middle,
  so the scripts scale by height/480. The mouse coordinates the game sees are shifted by the box's left margin in
  both directions (`game_menu_offset`), which keeps WinDrv's relative mouse (full screen: WM_MOUSEMOVE deltas from
  the centre, then SetCursorPos) consistent.

## Window, focus, input

- WinDrv: WM_KILLFOCUS in full screen → EndFullscreen, minimize, flag 0x198; WM_SIZE SIZE_RESTORED with the flag →
  ToggleFullscreen. The port's full screen follows SetDisplayMode/SetCooperativeLevel (`game_place_window`).
- In full screen the menus use relative mouse movement (`bWindowsMouseAvailable` false): on WM_MOUSEMOVE WinDrv
  takes the step from the centre of `GetClientRect` (the real client, the monitor's pixels) and puts the cursor
  back there with SetCursorPos. So in full screen the port leaves mouse coordinates as Windows gives them (mapping
  them to the game's pixels made every step huge: the cursor stuck to an edge). In a window, the menus use the
  absolute position (`WindowsMouseX/Y`), mapped to the game's pixels and the 4:3 box.

## Game speed

- HP.exe's main loop (FUN_10914ad8) measures each frame with RDTSC × GSecondsPerCycle (32.32 fixed point; the
  measured CPU speed matches the real TSC) and then asks `GetMaxTickRate`, which is 0 on a client: no limit. At
  240 frames a second (vsync on a 240 Hz monitor) the game's time runs ahead of the real one: the intro cut scene,
  run at 236 and at 59 frames a second, is 2 s ahead at 13 s and more later. Dialogue lines last
  `GetSoundDuration + 0.5` s of game time (baseDialog.DeliverDialog, CutScript) while the voice plays in real time,
  so their last words were cut. `[display] max_fps` (default 60, gpu9.c `limit_frame_rate`): with vsync it waits
  whole refreshes before the present, else a high-resolution waitable timer.

## Tests

`tools/run_test.ps1`: background window that never activates (`test.c`: activation messages filtered, ShowWindow
without activation, GetKeyState/GetCursorPos answered by the test), no sound (silent WASAPI/waveOut), input posted
as window messages at given seconds, frames saved by the renderer, `INI=HPTest.ini USERINI=UserTest.ini`. A
leftover `System\Running.ini` (killed run) makes the next start show the engine's safe-mode wizard: deleted first.
`focus:off` / `focus:on` events act out Alt+Tab.
