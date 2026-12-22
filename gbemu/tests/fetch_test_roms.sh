#!/bin/sh
# Downloads the test ROMs used by `make test` (not stored in the repository:
# they come from other projects with their own licences).
#   Blargg's GB test ROMs   github.com/retrio/gb-test-roms
#   dmg-acid2, cgb-acid2    github.com/mattcurrie (MIT)
#   µCity (homebrew game)   github.com/AntonioND/ucity (GPLv3)
set -e
cd "$(dirname "$0")"
mkdir -p roms games
[ -d roms/blargg ] || git clone -q --depth 1 https://github.com/retrio/gb-test-roms.git roms/blargg
curl -fsSL -o roms/dmg-acid2.gb https://github.com/mattcurrie/dmg-acid2/releases/download/v1.0/dmg-acid2.gb
curl -fsSL -o roms/cgb-acid2.gbc https://github.com/mattcurrie/cgb-acid2/releases/download/v1.1/cgb-acid2.gbc
curl -fsSL -o roms/dmg-acid2-ref.png https://raw.githubusercontent.com/mattcurrie/dmg-acid2/master/img/reference-dmg.png
curl -fsSL -o roms/cgb-acid2-ref.png https://raw.githubusercontent.com/mattcurrie/cgb-acid2/master/img/reference.png
curl -fsSL -o games/ucity.gbc https://github.com/AntonioND/ucity/releases/download/v1.3/ucity.gbc
echo "Test ROMs ready."
