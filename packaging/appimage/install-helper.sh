#!/bin/sh
# kyty-lodhw as a system service, from the AppImage (KytyPS5-Native.AppImage --install-helper runs this as root
# through sudo or pkexec). The socket /run/kyty-lodhw.sock belongs to the group "render" (every systemd
# distribution has it); --user <name> also puts that user in it. --remove takes the service away again (the
# group membership stays). It also turns zswap's shrinker off (/etc/tmpfiles.d/kytyps5-zswap.conf): with it on, zswap
# writes cold pages out to the swap device in the background, and the emulator's threads then wait on the disk for
# them while a game streams. --remove takes that away too.
# --helixsr DIR --setup SCRIPT (the AppImage passes both): HLX DLSS is built once on this PC for the user, by
# HelixSR's own setup from NVIDIA's DLSS DLL (kytyps5-helix-dlss@<user>.service, started at once and at every boot
# until it is built). The script and the HelixSR release are kept in /var/lib/kytyps5-native.
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
user= remove= helixsr= setup=
while [ $# -gt 0 ]; do
	case $1 in
	--user) user=${2:-}; shift 2 ;;
	--helixsr) helixsr=${2:-}; shift 2 ;;
	--setup) setup=${2:-}; shift 2 ;;
	--remove) remove=1; shift ;;
	*) echo "unknown option $1" >&2; exit 2 ;;
	esac
done
unit=/etc/systemd/system/kyty-lodhw.service
zswap_conf=/etc/tmpfiles.d/kytyps5-zswap.conf
zswap_param=/sys/module/zswap/parameters/shrinker_enabled
dlss_dir=/var/lib/kytyps5-native
dlss_unit=/etc/systemd/system/kytyps5-helix-dlss@.service
# SteamOS keeps /usr read-only and replaces it on updates: the helper goes under /var there. Fedora Atomic
# (Bazzite) has /usr/local as /var/usrlocal, which stays.
bin=/usr/local/bin
if [ -d /var/usrlocal ]; then
	bin=/var/usrlocal/bin
elif command -v steamos-readonly >/dev/null 2>&1 || [ ! -w /usr/local ]; then
	bin=/var/lib/kyty-lodhw
fi
if [ -n "$remove" ]; then
	systemctl disable --now kyty-lodhw.service 2>/dev/null || true
	rm -f "$unit" /usr/local/bin/kyty-lodhw /var/usrlocal/bin/kyty-lodhw /var/lib/kyty-lodhw/kyty-lodhw
	systemctl daemon-reload
	echo "kyty-lodhw removed"
	if [ -e "$zswap_conf" ]; then
		rm -f "$zswap_conf"
		echo "$zswap_conf removed (zswap's shrinker comes back with the next boot)"
	fi
	if [ -e "$dlss_unit" ]; then
		for u in $(systemctl list-units --all --plain --no-legend 'kytyps5-helix-dlss@*' | awk '{print $1}'); do
			systemctl disable --now "$u" 2>/dev/null || true
		done
		rm -f /etc/systemd/system/multi-user.target.wants/kytyps5-helix-dlss@*.service "$dlss_unit"
		rm -rf "$dlss_dir"
		systemctl daemon-reload
		echo "HLX DLSS build service removed (a DLL built already stays in the user's ~/.local/share/KytyPS5-Native)"
	fi
	exit 0
fi
getent group render >/dev/null || { echo "this system has no group 'render'" >&2; exit 1; }
dir=$(dirname "$(readlink -f "$0")")
install -Dm755 "$dir/kyty-lodhw" "$bin/kyty-lodhw"
command -v restorecon >/dev/null 2>&1 && restorecon "$bin/kyty-lodhw" 2>/dev/null || true
sed "s|@BIN@|$bin|g" "$dir/kyty-lodhw.service" > "$unit"
chmod 644 "$unit"
systemctl daemon-reload
# An update replaces the binary under a running helper: restart it, or the old one keeps serving.
systemctl enable kyty-lodhw.service
systemctl restart kyty-lodhw.service
systemctl --no-pager --lines=5 status kyty-lodhw.service || true
if [ -n "$user" ] && [ "$user" != root ]; then
	if id -nG "$user" | tr ' ' '\n' | grep -qx render; then
		echo "$user is in the group render already"
	else
		usermod -aG render "$user"
		echo "$user is now in the group render: log out and back in (or reboot) for it to apply"
	fi
fi
echo "kyty-lodhw installed: $bin/kyty-lodhw, $unit (socket /run/kyty-lodhw.sock, group render)"
# Only where the kernel has zswap's shrinker switch (zswap built in); without zswap nothing changes.
if [ -e "$zswap_param" ]; then
	printf '# KytyPS5-Native (--install-helper): zswap keeps compressed pages in RAM instead of writing them\n# to the swap device in the background. Remove with --install-helper --remove.\nw %s - - - - N\n' \
		"$zswap_param" > "$zswap_conf"
	chmod 644 "$zswap_conf"
	echo N > "$zswap_param" 2>/dev/null || true
	echo "zswap shrinker off: $zswap_conf (now and at every boot)"
fi
# HLX DLSS: built for the user once, in the background, by HelixSR's own setup (minutes; then it is there from the
# next game start). The setup needs the HelixSR release and Proton 11.0 (Steam's, or proton-cachyos-native-bc250).
if [ -n "$helixsr" ] && [ -n "$setup" ] && [ -n "$user" ] && [ "$user" != root ]; then
	zip=$(ls "$helixsr"/HelixSR-*.zip 2>/dev/null | sort | tail -1 || true)
	if [ -n "$zip" ] && [ -f "$setup" ] && [ -f "$dir/kytyps5-helix-dlss@.service.in" ]; then
		install -d "$dlss_dir/helixsr"
		rm -f "$dlss_dir"/helixsr/HelixSR-*.zip
		install -m644 "$zip" "$dlss_dir/helixsr/"
		install -m755 "$setup" "$dlss_dir/kytyps5-setup-helix-dlss.sh"
		command -v restorecon >/dev/null 2>&1 && restorecon -R "$dlss_dir" 2>/dev/null || true
		sed "s|@SCRIPT@|$dlss_dir/kytyps5-setup-helix-dlss.sh|" "$dir/kytyps5-helix-dlss@.service.in" > "$dlss_unit"
		chmod 644 "$dlss_unit"
		systemctl daemon-reload
		systemctl enable "kytyps5-helix-dlss@$user.service"
		systemctl start --no-block "kytyps5-helix-dlss@$user.service"
		echo "HLX DLSS: being built for $user in the background (a few minutes, once; log:" \
			"~$user/.local/share/KytyPS5-Native/hlx/logs/helix-dlss-setup.log)"
	else
		echo "HLX DLSS: not set up (no HelixSR release in this AppImage)"
	fi
fi
