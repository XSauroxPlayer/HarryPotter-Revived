"""Builds the game folder of Harry Potter e la Pietra Filosofale (Harry Potter and the Philosopher's Stone, KnowWonder
/ EA, 2001) from an installed copy of the game.

Usage: python tools/build.py [--src "Harry Potter e la Pietra Filosofale"] [--out game] [--port]

--src is the installed game's folder (System, Maps, Textures, Sounds, Music, Help, save). The Italian copy holds
both languages: the English texts (*.int) and voices (Sounds\\AllDialog.uax) next to the Italian ones. Left out:
SafeDisc's files (secdrv.sys, drvmgt.dll: the copy protection's driver, which Windows 10 and 11 no longer load),
the Support folder (the installer's uninstaller, registration and readme programs), shortcuts (*.lnk), and the
engine's own settings, log and cache if the copy was played (System\\HP.ini, User.ini, *.log: the game makes them
again).

The game's System\\Window.dll is renamed WindowHP.dll: Window.dll is the port's DLL, which forwards to it.
--port also copies the port's files (wrapper/build/out/Release/Window.dll, the launcher, HPRevived.ini when the
folder has none, docs/README-Revived.txt). The build fails if a file the game needs is missing.
"""
import argparse
import hashlib
import pathlib
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SKIP_FILES = {'secdrv.sys', 'drvmgt.dll', 'hp.ini', 'user.ini', 'hp.log', 'hprevived.log', 'hprevived.ini'}
SKIP_DIRS = {'support', 'cache'}
NEEDED = ['System/HP.exe', 'System/WindowHP.dll', 'System/Core.dll', 'System/Engine.dll', 'System/D3DDrv.dll',
          'System/WinDrv.dll', 'System/Galaxy.dll', 'System/Default.ini', 'System/DefUser.ini', 'System/HPBase.u',
          'System/HPMenu.ita', 'System/HPMenu.int', 'Sounds/AllDialog.uax', 'Sounds/AllDialog.ita_uax',
          'Maps/startup.unr', 'Maps/Entry.unr', 'Textures/HP_Basic.utx', 'Music/JS_Chess.umx', 'Help/Splash0.bmp']
HP_EXE_MD5 = None   # filled in NOTES.md once known


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--src', type=pathlib.Path, default=ROOT / 'Harry Potter e la Pietra Filosofale')
    ap.add_argument('--out', type=pathlib.Path, default=ROOT / 'game')
    ap.add_argument('--port', action='store_true', help="also copy the port's files")
    a = ap.parse_args()
    src, out = a.src.resolve(), a.out.resolve()
    if not (src / 'System' / 'HP.exe').is_file():
        sys.exit(f'{src}: no System\\HP.exe (not the installed game?)')

    n = 0
    for f in sorted(src.rglob('*')):
        rel = f.relative_to(src)
        if not f.is_file() or rel.parts[0].lower() in SKIP_DIRS:
            continue
        if f.name.lower() in SKIP_FILES or f.suffix.lower() == '.lnk':
            continue
        name = 'WindowHP.dll' if rel.as_posix().lower() == 'system/window.dll' else f.name
        dst = out / rel.parent / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not dst.exists() or dst.stat().st_size != f.stat().st_size or dst.stat().st_mtime < f.stat().st_mtime:
            shutil.copy2(f, dst)
        n += 1
    for need in NEEDED:
        if not (out / need).exists():
            sys.exit(f'{need} missing: the source is not the complete game')
    # HP.exe shows Help\Splash<language>.bmp at the start and stops when it is missing: the Italian copy has only
    # splashita.bmp, so English (Language=int) needs splashint.bmp. Splash0.bmp is the same logo, without text.
    if not (out / 'Help' / 'splashint.bmp').exists():
        shutil.copy2(out / 'Help' / 'Splash0.bmp', out / 'Help' / 'splashint.bmp')
    md5 = hashlib.md5((out / 'System' / 'HP.exe').read_bytes()).hexdigest()
    print(f'{n} files in {out}; HP.exe MD5 {md5}')

    if a.port:
        extra = [(ROOT / 'wrapper' / 'build' / 'out' / 'Release' / 'Window.dll', 'System/Window.dll')]
        launcher = ROOT / 'launcher' / 'build' / 'Release' / 'HarryPotter.exe'
        if launcher.parent.parent.exists():
            extra.append((launcher, 'HarryPotter.exe'))
        readme = ROOT / 'docs' / 'README-Revived.txt'
        if readme.exists():
            extra.append((readme, 'README-Revived.txt'))
        if not (out / 'HPRevived.ini').exists():
            extra.append((ROOT / 'wrapper' / 'HPRevived.ini', 'HPRevived.ini'))
        for f, name in extra:
            if not f.is_file():
                sys.exit(f'{f} missing')
            shutil.copy2(f, out / name)
        print('added: ' + ', '.join(name for _, name in extra))


if __name__ == '__main__':
    main()
