@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "VSCMD_SKIP_SENDTELEMETRY=1"
set "VSCMD_START_DIR=%CD%"
set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%V"
if not defined VSROOT exit /b 1
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
cd /d "%~dp0" || exit /b 1
@echo on
if not exist src\configure goto missing
if not exist zlib\zlib.h goto missing
set "DWVC=%VCToolsInstallDir%bin\Hostx64\x64"
set "ZLIB=%CD%\zlib"
if not exist z mkdir z || exit /b 1
pushd z || exit /b 1
copy /Y "%ZLIB%\zlib.h" zlib.h || exit /b 1
bash -c "sed 's/^#ifdef HAVE_UNISTD_H/#if 0/' ../zlib/zconf.h > zconf.h" || exit /b 1
for %%F in (adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate inftrees trees uncompr zutil) do cl /nologo /c /O2 /MT /I. /D_CRT_SECURE_NO_WARNINGS /I"%ZLIB%" "%ZLIB%\%%F.c" || exit /b 1
lib /nologo /out:zlib.lib adler32.obj compress.obj crc32.obj deflate.obj gzclose.obj gzlib.obj gzread.obj gzwrite.obj infback.obj inffast.obj inflate.obj inftrees.obj trees.obj uncompr.obj zutil.obj || exit /b 1
set "LIB=%CD%;%LIB%"
set "INCLUDE=%CD%;%ZLIB%;%INCLUDE%"
popd
bash build.sh || exit /b 1
@echo off
if /i not "%~1"=="--no-pause" pause
exit /b 0

:missing
echo Missing dependency sources. See BUILD-DigiWorld.md at the repository root.
if /i not "%~1"=="--no-pause" pause
exit /b 1
