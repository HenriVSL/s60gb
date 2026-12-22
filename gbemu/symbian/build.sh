#!/bin/sh
# Builds S60GB for S60 3rd Edition (GCCE, release) and packages it.
# Needs the toolchain from ../../toolchain/setup.sh.
#
# Output: sis/s60gb.sis   unsigned (for phones with installserver hacked)
#         sis/s60gb.sisx  self-signed (installs on any S60 3rd phone with
#                         "Software installation: All" enabled)
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
T=$(cd "$HERE/../../toolchain" && pwd)
export EPOCROOT=$T/sdk/s60_32/
export PATH=$T/gnupoc-bin:$PATH

cd "$HERE/group"
bldmake bldfiles
# abld exits 0 even when make fails, so check its output; never package a
# stale binary
rm -f "${EPOCROOT}epoc32/release/gcce/urel/s60gb.exe"
abld build gcce urel 2>&1 | tee abld.log | grep -v -e 'uninitialized value' -e 'deprecated' -e 'omit the defined' -e 'obsolete option -I-'
if grep -q -e '\*\*\* ' -e 'error:' abld.log || [ ! -f "${EPOCROOT}epoc32/release/gcce/urel/s60gb.exe" ]; then
    grep -e 'error' -e '\*\*\* ' abld.log
    echo "BUILD FAILED"
    exit 1
fi

cd "$HERE/sis"
# makesis needs real paths: point the epoc32/ entries at EPOCROOT
sed "s|\"epoc32/|\"${EPOCROOT}epoc32/|" s60gb.pkg > build.pkg
makesis build.pkg s60gb.sis

if [ ! -s selfsigned.key ]; then
    # throwaway development certificate; key is not passphrase-protected
    # (Symbian 9.x verifies RSA/SHA-1 certificates)
    openssl req -new -x509 -nodes -sha1 -newkey rsa:2048 -days 3650 \
        -subj "/CN=S60GB development" -keyout selfsigned.key -out selfsigned.cer
fi
signsis s60gb.sis s60gb.sisx selfsigned.cer selfsigned.key
rm -f dsaparam build.pkg
ls -l "$HERE/sis/"s60gb.sis*
