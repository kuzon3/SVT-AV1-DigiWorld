#!/usr/bin/env bash
set -euo pipefail
export PATH="$(cygpath -u "$DWVC"):$PWD/bin:$PATH"
export LC_ALL=C
which cl link make nasm
cd src
test "$(git rev-parse HEAD)" = 74e4393595cf2b5857f0da925c4e0dd74ea306e5
if ! test -f ffbuild/config.mak || test ../build.sh -nt ffbuild/config.mak; then
  set -x
  ./configure --toolchain=msvc --arch=x86_64 --prefix=../sdk --disable-static --enable-shared --disable-doc --disable-programs --disable-network --disable-autodetect --disable-debug --disable-avdevice --disable-avfilter --disable-swresample --disable-everything --enable-avutil --enable-avformat --enable-avcodec --enable-swscale --enable-protocol=file --enable-demuxer=matroska,mov --enable-muxer=matroska --enable-zlib --enable-decoder=h264,pgssub --enable-parser=h264,av1,aac,ac3,mlp,opus,flac --enable-bsf=extract_extradata,av1_metadata --disable-gpl --disable-nonfree 2>&1 | tee ../configure.log
fi
make -r -j6 install 2>&1 | tee ../make.log
ls -l ../sdk/bin/
