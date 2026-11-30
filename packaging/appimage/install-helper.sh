#!/bin/sh
# kyty-lodhw as a system service, from the AppImage (KytyPS5-Native.AppImage --install-helper runs this as root
# through sudo or pkexec). The socket /run/kyty-lodhw.sock belongs to the group "render" (every systemd
# distribution has it); --user <name> also puts that user in it. --remove takes the service away again (the
# group membership stays).
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
user= remove=
while [ $# -gt 0 ]; do
	case $1 in
	--user) user=${2:-}; shift 2 ;;
	--remove) remove=1; shift ;;
	*) echo "unknown option $1" >&2; exit 2 ;;
	esac
done
unit=/etc/systemd/system/kyty-lodhw.service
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
