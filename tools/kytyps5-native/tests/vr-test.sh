#!/bin/bash
# kytyps5-run.sh: the game's VR headset setting (~/.config/KytyPS5-Native/vr/<title id>, on or off). Runs the real script
# with a fake kyty_emulator that keeps its arguments, KYTY_VR_LINK and KYTY_VR_SETTING. Checks: no file and off (nothing
# passed, nothing said), on (--vr, the link and the menu's mark), --vr in the launcher's arguments with off, a link of the env
# file's own, a word that is neither, another game's file, a start from the launcher, off chosen and Restart game.
# Usage: bash tools/kytyps5-native/tests/vr-test.sh [kytyps5-run.sh]   (default: the one beside tests/)
# Needs bash, python3, flock. Works in a temp dir; systemctl, systemd-run and xprop are stubs. Exit status 0 when every
# check passed.
set -u
SRC=${1:-$(cd "$(dirname "$0")/.." && pwd)/kytyps5-run.sh}
FAILS=0
ID=TEST00001
check() { # <name> <shell condition>
	if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; FAILS=$((FAILS + 1)); echo "     args:"; sed 's/^/     /' "$T/emu-args" 2> /dev/null; grep -rh "VR headset" "$T/out" "$T/share" 2> /dev/null | sed 's/^/     log: /'; fi
}
vr() { [ "$(grep -cx -- --vr "$T/emu-args")" = "$1" ]; }
link() { [ "$(cat "$T/emu-link" 2> /dev/null)" = "$1" ]; } # ("unset": not in the environment)
marked() { [ "$(cat "$T/emu-setting" 2> /dev/null)" = "$1" ]; } # KYTY_VR_SETTING, the same
logged() { grep -rhq "$1" "$T/out" "$T/share" 2> /dev/null; }

setup() {
	T=$(mktemp -d /tmp/kyty-vr-test.XXXXXX)
	C=$T/config/KytyPS5-Native
	mkdir -p "$T/bin" "$T/stub" "$T/home" "$T/game/sce_sys" "$C/env" "$C/vr"
	cp -p "$SRC" "$T/bin/kytyps5-run.sh"
	printf '{"titleId": "%s", "contentVersion": "01.000.000"}\n' "$ID" > "$T/game/sce_sys/param.json"
	printf 'EBOOT' > "$T/game/eboot.bin"
	printf '#!/bin/bash\n[ "${1:-}" = --zar-cat ] && exit 1\nfor a; do [ "$a" = --game ] && printf "%%s\\n" "$@" > %q && echo "${KYTY_VR_LINK-unset}" > %q && echo "${KYTY_VR_SETTING-unset}" > %q; done\nexit 0\n' "$T/emu-args" "$T/emu-link" "$T/emu-setting" > "$T/bin/kyty_emulator"
	printf '#!/bin/sh\ncase "$*" in *show*) echo 0 ;; esac\nexit 0\n' > "$T/stub/systemctl"
	printf '#!/bin/sh\nexit 0\n' > "$T/stub/systemd-run"
	printf '#!/bin/sh\necho "GAMESCOPE_DISPLAY_HDR_ENABLED(CARDINAL) = 0"\n' > "$T/stub/xprop"
	printf 'import sys\n' > "$T/bin/kytyps5-decky.py"
	chmod +x "$T/bin/kyty_emulator" "$T/stub/"*
}
run() { # [launch options...]
	( cd "$T/bin" && exec env -i HOME="$T/home" PATH="$T/stub:$PATH" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/share" \
		XDG_RUNTIME_DIR="$T" GAMESCOPE_WAYLAND_DISPLAY=gamescope-test KYTYPS5_SCREEN=1920x1080 \
		./kytyps5-run.sh "$T/game" --keep-steam "$@" < /dev/null > "$T/out" 2>&1 )
}

echo "== no file: as before"
setup; run
check "started" '[ -s "$T/emu-args" ]'
check "no --vr, no link, no mark" 'vr 0 && link unset && marked unset'
check "nothing logged" '! logged "VR headset"'
cp "$T/emu-args" /tmp/kyty-vr-test-args.$$; sed -i "s#$T#T#g" /tmp/kyty-vr-test-args.$$
rm -rf "$T"

echo "== off: the same start"
setup; printf 'off\n' > "$C/vr/$ID"; run
check "no --vr, no link, no mark" 'vr 0 && link unset && marked unset'
check "nothing logged" '! logged "VR headset"'
check "the same arguments as without a file" 'sed "s#$T#T#g" "$T/emu-args" | cmp -s - /tmp/kyty-vr-test-args.$$'
rm -rf "$T" /tmp/kyty-vr-test-args.$$

echo "== on"
setup; printf ' on \r\n' > "$C/vr/$ID"; run
check "--vr once, the usual link, the mark" 'vr 1 && link 1 && marked on'
check "logged" 'logged "VR headset on (from .*/vr/$ID, KYTY_VR_LINK=1)"'
rm -rf "$T"

echo "== off, with --vr in the launcher's arguments"
setup; printf 'off\n' > "$C/vr/$ID"; run --launcher -- --game "$T/game" --vr
check "theirs, without the mark" 'vr 1 && link unset && marked unset'
rm -rf "$T"

echo "== on, then off and Restart game"
setup; printf 'on\n' > "$C/vr/$ID"
sed -i '$d' "$T/bin/kyty_emulator" # (its exit 0)
printf 'echo "${KYTY_VR_SETTING-unset}" >> %q\n[ -e %q ] && exit 0\n: > %q\nprintf "off\\n" > %q\nexit "$KYTY_RESTART_EXIT_CODE"\n' \
	"$T/settings" "$T/once" "$T/once" "$C/vr/$ID" >> "$T/bin/kyty_emulator"
run
check "the second start has nothing of it" 'vr 0 && link unset && marked unset && [ "$(tr "\n" " " < "$T/settings")" = "on unset " ]'
rm -rf "$T"

echo "== on, with a link of the env file's own"
setup; printf 'on\n' > "$C/vr/$ID"; printf 'KYTY_VR_LINK=41234\n' > "$C/env/$ID"; run
check "its port" 'vr 1 && link 41234'
rm -rf "$T"
setup; printf 'on\n' > "$C/vr/$ID"; printf 'KYTY_VR_LINK=0\n' > "$C/env/$ID"; run
check "a headset on this PC (0)" 'vr 1 && link 0'
rm -rf "$T"

echo "== a word that is neither"
setup; printf 'yes\n' > "$C/vr/$ID"; run
check "no --vr, no link" 'vr 0 && link unset'
check "said so" "logged \"vr/\$ID is 'yes', not on or off: left out\""
rm -rf "$T"

echo "== another game's file"
setup; printf 'on\n' > "$C/vr/OTHER0001"; run
check "not this game's" 'vr 0 && link unset'
rm -rf "$T"

echo "== a start from the launcher"
setup; printf 'on\n' > "$C/vr/$ID"; run --launcher -- --game "$T/game"
check "--vr and the link" 'vr 1 && link 1'
rm -rf "$T"

[ "$FAILS" = 0 ] && echo "all passed" || echo "$FAILS failed"
exit "$FAILS"
