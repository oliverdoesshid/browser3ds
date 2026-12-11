#!/bin/sh
# Build browser3ds.3dsx and browser3ds.cia. Run it in the project folder: bash build.sh
set -e
cd "$(dirname "$0")"

if [ -z "${DEVKITPRO:-}" ] && [ -n "${DEVKITARM:-}" ]; then
	DEVKITPRO=${DEVKITARM%/devkitARM}
fi
DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}
export DEVKITPRO DEVKITARM
export PATH="$DEVKITPRO/tools/bin:$DEVKITARM/bin:$PATH"

if [ ! -f "$DEVKITARM/3ds_rules" ]; then
	echo "devkitPro was not found in $DEVKITPRO." >&2
	echo "Set DEVKITPRO, or on Windows run build.cmd." >&2
	exit 1
fi

# A .cia from an earlier build must not pass for this build: when makerom
# is missing, make skips the .cia and says so.
rm -f browser3ds.cia
make -j4
# The folder keeps only what a user needs: the .3dsx and the .cia. The
# linker files and the icon data come back on the next build.
rm -f browser3ds.elf browser3ds.map browser3ds.smdh ./*.tmp
if [ -f browser3ds.cia ]; then
echo "Done: $(pwd)/browser3ds.cia"
else
echo "Done: $(pwd)/browser3ds.3dsx"
fi
