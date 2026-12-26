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
if not defined DW_MEDIA_SDK set "DW_MEDIA_SDK=%CD%\tools\media-build\sdk"
set "SDK=%DW_MEDIA_SDK%"
set "OUT=%CD%\Bin\Standalone"
set "BLD=%CD%\build-digiworld\media-release"
if not exist "%SDK%\bin\avformat.lib" (
    echo Missing the FFmpeg SDK. See BUILD-DigiWorld.md or set DW_MEDIA_SDK.
    goto failed
)
@echo on
cmake -S . -B "%BLD%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_APPS=ON -DBUILD_TESTING=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DDW_MEDIA_SDK:PATH=%SDK%" "-DCMAKE_OUTPUT_DIRECTORY:PATH=%BLD%\stage" || goto failed
cmake --build "%BLD%" --target SvtAv1EncApp --parallel 6 || goto failed
if not exist "%OUT%" mkdir "%OUT%" || goto failed
for %%D in (avformat-63 avcodec-63 avutil-61 swscale-10) do copy /Y "%SDK%\bin\%%D.dll" "%OUT%\%%D.dll" || goto failed
copy /Y "%BLD%\stage\SvtAv1EncApp.exe" "%OUT%\SVT-AV1-DigiWorld.exe" || goto failed
"%OUT%\SVT-AV1-DigiWorld.exe" --version || goto failed
@echo off
echo Standalone package ready in Bin\Standalone
if /i not "%~1"=="--no-pause" pause
exit /b 0
:failed
@echo off
echo Build failed.
if /i not "%~1"=="--no-pause" pause
exit /b 1
