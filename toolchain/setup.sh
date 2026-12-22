#!/bin/sh
# Sets up a Linux toolchain for S60 3rd Edition FP2 (Nokia E72) under
# this folder. Every step is skipped when its output already exists,
# so the script can be re-run after fixing a failure.
#
# Inputs (already downloaded into downloads/):
#   arm-2010.09-54-arm-none-symbianelf-i686-pc-linux-gnu.tar.bz2
#       CodeSourcery GCCE 4.5.1, from the archive.org mirror of Sourcery
#   S60_3rd_Edition_SDK_Feature_Pack_2_v1_1_en.zip
#       Nokia S60 3rd Ed FP2 SDK, from archive.org (nokia_sdks_n_dev_tools)
#   gnupoc-src/  git clone of github.com/mstorsjo/gnupoc-package
#
# Host packages needed (Arch): lib32-glibc (32-bit compiler),
#   openssl, zlib, gcc, make, autoconf/automake/libtool (unshield).
#
# Result:
#   arm-2010.09/   compiler          eka2-tools/  elf2e32, rcomp, makesis...
#   sdk/s60_32/    EPOCROOT          gnupoc-bin/  bldmake/abld wrappers
set -e

T=$(cd "$(dirname "$0")" && pwd)
GCC=$T/arm-2010.09
TOOLS=$T/eka2-tools
SDK=$T/sdk/s60_32
WRAP=$T/gnupoc-bin
SRC=$T/gnupoc-src
DL=$T/downloads
BUILD=$T/build

step() { printf '\n=== %s\n' "$*"; }

step "1/5 compiler (CodeSourcery arm-none-symbianelf 2010.09)"
if [ ! -x "$GCC/bin/arm-none-symbianelf-gcc" ]; then
    tar -xjf "$DL/arm-2010.09-54-arm-none-symbianelf-i686-pc-linux-gnu.tar.bz2" -C "$T"
fi
"$GCC/bin/arm-none-symbianelf-gcc" --version | head -1
if [ ! -f "$GCC/.eh_fixed" ]; then
    # GCC 4.5+ keeps the unwinder in libgcc_eh.a; Symbian links only
    # libgcc.a, so merge it in (gnupoc does the same for 2011.09).
    (cd "$SRC/tools" && ./fix_csl_gcc_eh "$GCC")
    touch "$GCC/.eh_fixed"
fi

step "2/5 unshield (patched version bundled with gnupoc)"
if [ ! -x "$BUILD/unshield-svn/src/unshield" ]; then
    mkdir -p "$BUILD"
    tar -xzf "$SRC/sdks/unshield/unshield-svn-3953.tar.gz" -C "$BUILD"
    (cd "$BUILD/unshield-svn" && ./configure --enable-shared=no && make)
fi
# the install script runs sdks/unshield/unshield; replace the 32-bit prebuilt
cp "$BUILD/unshield-svn/src/unshield" "$SRC/sdks/unshield/unshield"

step "3/5 native SDK tools (elf2e32, rcomp, makesis, ...)"
if [ ! -x "$TOOLS/bin/elf2e32" ]; then
    (cd "$SRC/tools" && ./install_eka2_tools "$TOOLS")
fi

step "4/5 S60 3rd Edition FP2 SDK"
if [ ! -d "$SDK/epoc32/include" ]; then
    (cd "$SRC/sdks" && ./install_gnupoc_s60_32 "$DL/S60_3rd_Edition_SDK_Feature_Pack_2_v1_1_en.zip" "$SDK")
fi

step "5/5 build wrappers"
if [ ! -f "$WRAP/wrapper.sh" ]; then
    (cd "$SRC/sdks" && ./install_wrapper "$WRAP")
fi
sed -i "s|^EKA2TOOLS=.*|EKA2TOOLS=$TOOLS/bin:$GCC/bin|" "$WRAP/gnupoc-common.sh"

cat <<EOF

Toolchain ready. To build S60GB:
    sh $(dirname "$T")/gbemu/symbian/build.sh
EOF
