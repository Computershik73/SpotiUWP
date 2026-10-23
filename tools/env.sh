#!/bin/bash
# Toolchain locations for the Windows Phone 8.1 (32-bit ARM) cross build.
#
# The compilers are the Windows 10 Mobile build's: VS2022 (the last Visual
# Studio whose toolset still has the 32-bit ARM compiler and libraries),
# clang-cl/lld-link from LLVM, Rust nightly with the thumbv7a-uwp-windows-msvchf
# target from gecko-w10m. Override any path from the environment when your
# install lives elsewhere. What changes is what the binaries link against:
#
#   * the API surface is the Windows Phone 8.1 SDK's (WindowsPhoneCore.lib,
#     ws2_32.lib, ...), whose api-set names an 8.1 phone resolves. The Windows
#     10 SDK's um import libraries are never on the library path;
#   * the C and C++ runtime is linked statically (libcmt, libcpmt,
#     libvcruntime, libucrt): an 8.1 phone has neither the UCRT nor
#     vcruntime140, only msvcr120_app, which a C++20 compiler cannot use;
#   * WinRT is projected from the phone's own Windows.winmd (cppwinrt), so a
#     Windows 10 API used by mistake fails the build, not the phone.
#
# build/phonelib (tools/make-phonelib.py) holds mincore.lib -- the name the
# Rust target links -- made from the phone's libraries, and stand-ins for
# kernel32.lib and the other libraries std names, which an 8.1 phone does not
# have as such.
#
# Headers stay at the 22621 SDK: with WINAPI_FAMILY_PHONE_APP and _WIN32_WINNT
# 0x0603 they hide most of what an 8.1 phone lacks. The static UCRT comes from
# 15063, the oldest SDK with an ARM one.

ENV_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

: "${VS_TOOLS:=C:/Program Files/Microsoft Visual Studio/2022/Enterprise/VC/Tools/MSVC/14.44.35207}"
: "${WINSDK:=C:/Program Files (x86)/Windows Kits/10}"
: "${WINSDK_INC:=10.0.22621.0}"
: "${WINSDK_LIB:=10.0.15063.0}"
: "${LLVM_BIN:=C:/Program Files/LLVM/bin}"
# The Windows Phone 8.1 SDK (Visual Studio 2013 Update 2+) and the Windows
# 8.1 SDK's packaging tools.
: "${WPK:=C:/Program Files (x86)/Windows Phone Kits/8.1}"
: "${KITS81_BIN:=C:/Program Files (x86)/Windows Kits/8.1/bin/x86}"

export VS_TOOLS WINSDK WINSDK_INC WINSDK_LIB LLVM_BIN WPK KITS81_BIN

WPK_LIB="$WPK/lib/ARM"
WPK_WINMD="$WPK/References/CommonConfiguration/Neutral/Windows.winmd"
PHONELIB="$ENV_ROOT/build/phonelib"
export WPK_LIB WPK_WINMD PHONELIB

LLVM_BIN_U="$(cygpath -u "$LLVM_BIN")"
export PATH="$LLVM_BIN_U:$HOME/.cargo/bin:$PATH"

export INCLUDE="$VS_TOOLS/include;$WINSDK/Include/$WINSDK_INC/ucrt;$WINSDK/Include/$WINSDK_INC/shared;$WINSDK/Include/$WINSDK_INC/um;$WINSDK/Include/$WINSDK_INC/winrt"
export LIB="$(cygpath -m "$PHONELIB");$VS_TOOLS/lib/arm;$WINSDK/Lib/$WINSDK_LIB/ucrt/arm;$WPK_LIB"

# msys2/git-bash rewrites arguments that look like paths (/nologo, /OUT:...)
# on their way to Windows programs.
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"

CL_ARM="$VS_TOOLS/bin/Hostx64/arm/cl.exe"
SDK_BIN="$WINSDK/bin/$WINSDK_INC/x64"
CPPWINRT="$WINSDK/bin/$WINSDK_INC/x64/cppwinrt.exe"
export CL_ARM SDK_BIN CPPWINRT
export PYTHONUTF8=1
export VSLANG=1033
