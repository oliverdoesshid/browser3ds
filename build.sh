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

make -j4
if [ -f browser3ds.cia ]; then
echo "Done: $(pwd)/browser3ds.cia"
else
echo "Done: $(pwd)/browser3ds.3dsx"
fi
