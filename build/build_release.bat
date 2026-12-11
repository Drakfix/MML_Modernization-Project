@echo off
REM One command to produce an updated installer after any code change.
REM Rebuilds mml.dll and the 64-bit engine with the start menu, re-assembles the package, and
REM rebuilds the installer and the portable zip for RecompLauncher (tools\make_portable.py).
REM Set MML_GAME_DIR to your game folder first (it holds the wrapper DLLs and the intro).
setlocal
set "ROOT=%~dp0.."
pushd "%ROOT%"
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

if "%MML_GAME_DIR%"=="" (
  echo Set MML_GAME_DIR to your game folder first, e.g.:
  echo   set "MML_GAME_DIR=C:\Games\Mega Man Legends"
  popd & pause & exit /b 1
)

if "%RECOMP_CLANG%"=="" (
  echo Set RECOMP_CLANG to the NDK's clang-cl.exe first: the 64-bit standalone game needs it, and
  echo mml.dll's generated code runs faster built with it, e.g.:
  echo   set "RECOMP_CLANG=C:\android-ndk\toolchains\llvm\prebuilt\windows-x86_64\bin\clang-cl.exe"
  popd & pause & exit /b 1
)

echo [1/4] Building mml.dll and the standalone game (64-bit)...
call "%ROOT%\native\build.bat"
if errorlevel 1 (echo mml.dll build failed & popd & pause & exit /b 1)
call "%ROOT%\native\build_runner.bat" x64
if errorlevel 1 (echo mml_run64.exe build failed & popd & pause & exit /b 1)

echo [2/4] Assembling the release package...
python "%ROOT%\tools\make_patcher.py"
if errorlevel 1 (echo make_patcher failed & popd & pause & exit /b 1)

echo [3/4] Building the installer...
python -m PyInstaller --noconfirm --onefile --windowed --name "MML-Setup" ^
  --icon "%ROOT%\art\mml.ico" --add-data "%ROOT%\dist\release\game-files;game-files" ^
  --add-data "%ROOT%\dist\release\CAPCOM.AVI;." --add-data "%ROOT%\art\mml.ico;." --paths "%ROOT%\src" ^
  --paths "%ROOT%\tools\voice" --hidden-import build_jp_voices --hidden-import build_subtitles ^
  --distpath "%ROOT%\dist" --workpath "%TEMP%\mml_isetup" --specpath "%TEMP%\mml_isetup" ^
  "%ROOT%\src\mml_installer.py"
if errorlevel 1 (echo installer build failed & popd & pause & exit /b 1)

echo [4/4] Building the portable zip for RecompLauncher...
python "%ROOT%\tools\make_portable.py"
if errorlevel 1 (echo make_portable failed & popd & pause & exit /b 1)

echo.
echo Done. Updated installer: %ROOT%\dist\MML-Setup.exe
echo Portable zip for RecompLauncher: %ROOT%\dist\MML-*-windows-x64.zip
popd & pause
