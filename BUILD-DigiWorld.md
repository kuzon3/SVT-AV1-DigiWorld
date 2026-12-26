# Build DigiWorld on Windows x64

The tested configuration uses a 64-bit Windows PC with AVX2, Visual Studio C++ x64 build tools and the Windows SDK, CMake, Ninja and NASM. Use a short checkout path. The scripts locate MSVC with vswhere. The encoder runs on the CPU.

## Supply the FFmpeg SDK

If you have a compatible MSVC SDK, set the environment variable `DW_MEDIA_SDK` to its absolute directory before building. It must have headers under `include`, plus import libraries (`avformat.lib`, `avcodec.lib`, `avutil.lib`, `swscale.lib`) and the four versioned DLLs under `bin`. The default is `tools\media-build\sdk`.

To build the tested SDK configuration, install Git for Windows with Git Bash, GNU Make for MSYS2, and NASM. Make sure `bash` launches Git Bash with access to `cygpath`. GNU Make must be available as `make` on its PATH or in `tools\media-build\bin`. Use clean dependency checkouts with LF line endings. From the repository root in Command Prompt, run the following commands once.

```bat
git -c core.autocrlf=false clone --branch n9.1 --single-branch https://github.com/FFmpeg/FFmpeg.git tools\media-build\src
git -c core.autocrlf=false clone --branch v1.3.1 --single-branch https://github.com/madler/zlib.git tools\media-build\zlib
tools\media-build\build.cmd
```

The [SDK script](tools/media-build/build.sh) checks FFmpeg commit `74e4393595cf2b5857f0da925c4e0dd74ea306e5`. The [Windows wrapper](tools/media-build/build.cmd) builds zlib 1.3.1 for compressed Matroska data with a private Windows configuration header. Keep these dependency folders separate from files intended for commit. Neither the dependencies nor the compiled libraries are in this source package.

## Build the application

Double-click [Build-DigiWorld.bat](Build-DigiWorld.bat) or run it from the repository root. Use `--no-pause` for unattended builds. The script selects the static SVT library and the shared FFmpeg SDK. A plain upstream CMake build without the SDK omits the native media integration.

```bat
Build-DigiWorld.bat
cd Bin\Standalone
SVT-AV1-DigiWorld.exe --version
SVT-AV1-DigiWorld.exe --help
```

Keep the executable together with `avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll` and `swscale-10.dll`. The application does not invoke an FFmpeg executable or Python. The [README](README.md) has an example encode. Clean Windows and lower-memory hardware validation remain open.

## Source and notices

Keep the [upstream README](README.upstream.md), [license](LICENSE.md), [BSD 2-Clause notice](LICENSE-BSD2.md), [patent notice](PATENTS.md) and third-party notices. The media build uses shared [FFmpeg](https://github.com/FFmpeg/FFmpeg/tree/74e4393595cf2b5857f0da925c4e0dd74ea306e5) libraries with GPL and nonfree components disabled and [zlib](https://github.com/madler/zlib/tree/v1.3.1). Review the matching license notices, corresponding source and build materials before distributing any binary package.
