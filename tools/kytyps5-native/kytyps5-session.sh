#!/bin/bash
# KytyPS5-Native session wrapper: remove with kytyps5-run.sh --remove-session-wrapper
# gamescope-session-plus sources this file after the distribution's client settings. It splits the
# command into words itself, including any OpenGamepadUI options, before starting it on the chosen GPU.
if [ "${BASH_SOURCE[0]}" != "$0" ]; then
	CLIENTCMD=${STEAMCMD:-$CLIENTCMD}
	# ogui-steam can run Steam under OpenGamepadUI. Keep the overlay outside the loop so the
	# shutdown fallback still signals the Steam command we started.
	case $CLIENTCMD in
	"opengamepadui "*" -- "*) CLIENTCMD="${CLIENTCMD%% -- *} -- /bin/bash ${BASH_SOURCE[0]} ${CLIENTCMD#* -- }" ;;
	*) CLIENTCMD="/bin/bash ${BASH_SOURCE[0]} $CLIENTCMD" ;;
	esac
	STEAMCMD=$CLIENTCMD
	return
fi

# As the foreground client we already run in the session's user unit. Returning from here takes
# gamescope down too, so stay until Steam exits on its own or the session asks to shut down.
set -u
state=$XDG_RUNTIME_DIR/kytyps5-${0##*/}.steam
flag=$state.pause
boot=$(cat /proc/sys/kernel/random/boot_id)
share=${XDG_DATA_HOME:-$HOME/.local/share}/KytyPS5-Native
power_requested() {
	[ -e "${STEAMOS_STEAM_REBOOT_SENTINEL:-}" ] || [ -e "${STEAMOS_STEAM_SHUTDOWN_SENTINEL:-}" ] ||
		[ -e "${REBOOT_SENTINEL:-}" ] || [ -e "${SHUTDOWN_SENTINEL:-}" ]
}

restore=0
# A new session cannot own a previous session's request, even if a PID has been reused.
rm -f "$flag"
while :; do
	"$@" <&0 &
	child=$!
	echo "$boot $$ $child $EPOCHSECONDS" > "$state"
	if [ "$restore" = 1 ] && [ -e "$share/.mangoapp-was-on" ]; then
		rm -f "$share/.mangoapp-was-on"
		systemctl --user start gamescope-mangoapp.service
	fi
	wait "$child"
	rc=$?
	# Read the request before acknowledging the stop. Even a game that exits at once can then
	# release the flag without making its Steam shutdown look like an ordinary quit.
	request=()
	[ -f "$flag" ] && mapfile -t request < "$flag"
	rm -f "$state"
	power_requested && exit "$rc"
	read -r from pid since steam unit <<< "${request[0]:-}"
	if [ -z "$boot" ] || [ "$from" != "$boot" ] || [ "$steam" != "$child" ] ||
		! [[ $pid =~ ^[1-9][0-9]*$ && $since =~ ^[1-9][0-9]*$ ]]; then
		rm -f "$flag"
		exit "$rc"
	fi
	# A launcher whose Steam was slow to quit gives up but leaves its request: a Steam that exits
	# soon after comes back. Long after, a request whose owner is gone is a leftover: an ordinary quit.
	if ! kill -0 "$pid" 2>/dev/null && ! (( since <= EPOCHSECONDS && EPOCHSECONDS - since < 300 )); then
		rm -f "$flag"
		exit "$rc"
	fi
	# SIGKILL leaves no exit trap. Bound the wait to a day even if another process gets the same PID.
	while [ -f "$flag" ] && kill -0 "$pid" 2>/dev/null && (( since <= EPOCHSECONDS && EPOCHSECONDS - since < 86400 )); do
		power_requested && exit "$rc"
		sleep 1
	done
	rm -f "$flag"
	# Restore here so the plugins come back even when the game unit was killed, before the new
	# frontend connects. The last two lines are the Decky script and the game's log (paths can have spaces).
	if [ "${#request[@]}" = 3 ]; then
		timeout 90 python3 "${request[1]}" enable >> "${request[2]}" 2>&1
	fi
	power_requested && exit "$rc"
	restore=1
done
