#!/bin/bash
# Toolchain locations for the ARM32 (Windows 10 Mobile) cross build.
#
# The same toolchain gecko-w10m builds Gecko with: VS2022 (the last Visual
# Studio whose toolset still has the 32-bit ARM compiler and libraries),
# clang-cl/lld-link from LLVM, and the Windows SDK. Override any of these from
# the environment when your install lives elsewhere.
#
# Libraries are pinned to the 15063 SDK -- Windows 10 Mobile 1703, the oldest
# OS this app supports -- so no import names an api-set the phone does not
# have. Headers stay at 22621, the newest SDK that still ships 32-bit ARM
# (26100 dropped it). mincore.lib, which the Rust target links, is not in the
# 15063 SDK for ARM, so 22621's is found after it.
#
# The plain lib/arm comes before lib/arm/store so the CRT import is named
# vcruntime140.dll, not vcruntime140_app.dll: the package carries the app
# (UWP) build of that runtime under the plain name, as gecko-w10m does,
# because a phone on 1607 would not resolve the _app name without the VCLibs
# framework package.

: "${VS_TOOLS:=C:/Program Files/Microsoft Visual Studio/2022/Enterprise/VC/Tools/MSVC/14.44.35207}"
: "${WINSDK:=C:/Program Files (x86)/Windows Kits/10}"
: "${WINSDK_INC:=10.0.22621.0}"
: "${WINSDK_LIB:=10.0.15063.0}"
: "${WINSDK_LIB_NEW:=10.0.22621.0}"
: "${LLVM_BIN:=C:/Program Files/LLVM/bin}"

export VS_TOOLS WINSDK WINSDK_INC WINSDK_LIB WINSDK_LIB_NEW LLVM_BIN

LLVM_BIN_U="$(cygpath -u "$LLVM_BIN")"
export PATH="$LLVM_BIN_U:$HOME/.cargo/bin:$PATH"

export INCLUDE="$VS_TOOLS/include;$WINSDK/Include/$WINSDK_INC/ucrt;$WINSDK/Include/$WINSDK_INC/shared;$WINSDK/Include/$WINSDK_INC/um;$WINSDK/Include/$WINSDK_INC/winrt;$WINSDK/Include/$WINSDK_INC/cppwinrt"
export LIB="$VS_TOOLS/lib/arm;$VS_TOOLS/lib/arm/store;$WINSDK/Lib/$WINSDK_LIB/ucrt/arm;$WINSDK/Lib/$WINSDK_LIB/um/arm;$WINSDK/Lib/$WINSDK_LIB_NEW/um/arm"

# msys2/git-bash rewrites arguments that look like paths (/nologo, /OUT:...)
# on their way to Windows programs.
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"

CL_ARM="$VS_TOOLS/bin/Hostx64/arm/cl.exe"
SDK_BIN="$WINSDK/bin/$WINSDK_INC/x64"
export CL_ARM SDK_BIN
export PYTHONUTF8=1
export VSLANG=1033
