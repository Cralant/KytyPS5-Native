#!/bin/bash
# HLX DLSS, once per PC: HelixSR's own setup builds its DLSS Model E network here from NVIDIA's DLSS DLL (it asks
# before downloading that DLL). The built files contain NVIDIA's work, so they are made on each PC and never shipped.
# kytyps5-run.sh starts it by itself with --auto after a game exits (unattended: HelixSR's --yes, which downloads
# NVIDIA's DLL under NVIDIA's license; KYTYPS5_HLX_DLSS_AUTO=0 turns that off). By hand, with HelixSR's questions:
# `kytyps5-native --setup-helix-dlss` (package) or `KytyPS5-Native-x86_64.AppImage --setup-helix-dlss`; other
# arguments go to helixsr-setup.sh. The result goes where kytyps5-run.sh's HLX home expects it:
#   ${XDG_DATA_HOME:-~/.local/share}/KytyPS5-Native/hlx/dlls/hlx-dlss/helixsr.dll (+ helixsr.ini)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SHARE=${XDG_DATA_HOME:-$HOME/.local/share}/KytyPS5-Native
AUTO=0
shim=
cleanup() {
	[ -n "$shim" ] && rm -rf -- "$shim"
	# --auto: a failure (any exit without the DLL) waits a day before the next automatic try
	[ $AUTO = 1 ] && [ ! -f "$SHARE/hlx/dlls/hlx-dlss/helixsr.dll" ] && touch "$SHARE/hlx/dlls/.hlx-dlss-failed"
	return 0
}
trap cleanup EXIT
if [ "${1:-}" = --auto ]; then
	# Unattended (kytyps5-run.sh, in a user unit of its own at idle priority): no questions, a log, and a stamp
	# after a failure so the next exits do not retry for a day.
	AUTO=1
	shift
	mkdir -p "$SHARE/hlx/logs" "$SHARE/hlx/dlls"
	exec >>"$SHARE/hlx/logs/helix-dlss-setup.log" 2>&1 </dev/null
	echo "== $(date) automatic HLX DLSS setup"
	set -- --yes "$@"
	# HelixSR would offer to install numpy with sudo: never from here (its portable Python instead, ~67 MB once)
	python3 -c 'import numpy' 2>/dev/null || export HELIXSR_FORCE_PORTABLE=1
fi

# The HelixSR release: the AppImage's copy next to this script, else the helixsr package's (as kytyps5-run.sh).
ZIP=$(ls "$HERE"/helixsr/HelixSR-*.zip 2>/dev/null | sort | tail -1 || true)
[ -n "$ZIP" ] || ZIP=$(ls /usr/share/helixsr/HelixSR-*.zip 2>/dev/null | sort | tail -1 || true)
[ -n "$ZIP" ] || { echo "No HelixSR release found (the AppImage's helixsr/, or the helixsr package)." >&2; exit 1; }
NAME=$(basename "$ZIP" .zip)

# Proton 11.0 runs the setup's shader compiler (the same choice as kytyps5-run.sh's HLX helper).
WINE=
for p in "${KYTY_HLX_PROTON:-}" /usr/share/steam/compatibilitytools.d/proton-cachyos-native-bc250/files \
         "$HOME/.local/share/Steam/steamapps/common/Proton 11.0/files"; do
	[ -n "$p" ] && [ -x "$p/bin/wine" ] && { WINE=$p/bin/wine; break; }
done
[ -n "$WINE" ] || { echo "No Proton 11.0 found: install proton-cachyos-native-bc250, or Proton 11.0 in Steam." >&2; exit 1; }

WORK=$SHARE/helixsr-release
REL=$WORK/$NAME
DEST=$SHARE/hlx/dlls/hlx-dlss
if [ ! -x "$REL/helixsr-setup.sh" ]; then
	mkdir -p "$WORK"
	python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$ZIP" "$WORK"
	chmod +x "$REL/helixsr-setup.sh" "$REL/helixsr-uninstall.sh"
	find "$REL/setup" -type f \( -name '*.sh' -o -name 'launch_synth' \) -exec chmod +x {} +
fi

shim=$(mktemp -d "${TMPDIR:-/tmp}/kyty-helix-wine.XXXXXXXX")
ln -s "$WINE" "$shim/wine"
if [ $AUTO = 0 ]; then
	echo "HelixSR's setup will ask before downloading NVIDIA's DLSS DLL. When it shows a list of PC games at the"
	echo "end, press Enter on an empty line: KytyPS5-Native does not need HelixSR in any PC game."
	echo
fi
PATH="$shim:$PATH" "$REL/helixsr-setup.sh" --no-fg "$@" || true

# The ZIP's helixsr.dll holds only code; the built one carries the network (several times larger).
DLL=$REL/HelixSR/helixsr.dll
if [ -f "$DLL" ] && [ "$(stat -c %s "$DLL")" -ge 20000000 ]; then
	mkdir -p "$DEST"
	cp -p "$DLL" "$REL/HelixSR/helixsr.ini" "$DEST/"
	rm -f "$SHARE/hlx/dlls/.hlx-dlss-failed"
	echo
	echo "HLX DLSS is ready: choose it as the upscaler before starting a game (launcher, or the in-game menu)."
else
	echo
	echo "HLX DLSS was not built (see HelixSR's messages above). HLX FSR 4 keeps working." >&2
	exit 1
fi
