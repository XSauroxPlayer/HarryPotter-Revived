@echo off
rem Builds wrapper\build\out\Release\Window.dll (32-bit) and launcher\build\Release\HarryPotter.exe.
rem Needs Visual Studio 2022 with the C++ desktop tools.
setlocal
set "CMAKE=%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" set CMAKE=cmake
cd /d "%~dp0"
if not exist wrapper\build\CMakeCache.txt (
    "%CMAKE%" -S wrapper -B wrapper\build -A Win32 || exit /b 1
)
"%CMAKE%" --build wrapper\build --config Release -- /m /v:minimal || exit /b 1
if exist game\System\WindowHP.dll copy /y wrapper\build\out\Release\Window.dll game\System\ >nul
if not exist launcher\build mkdir launcher\build
if exist game\System\hp.ico copy /y game\System\hp.ico launcher\build\hp.ico >nul
if not exist launcher\build\CMakeCache.txt (
    "%CMAKE%" -S launcher -B launcher\build -A Win32 || exit /b 1
)
"%CMAKE%" --build launcher\build --config Release -- /m /v:minimal || exit /b 1
if exist game\System\WindowHP.dll copy /y launcher\build\Release\HarryPotter.exe game\ >nul
echo wrapper\build\out\Release\Window.dll launcher\build\Release\HarryPotter.exe
