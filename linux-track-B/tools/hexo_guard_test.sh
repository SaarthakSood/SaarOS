#!/bin/bash
# Run as root inside a throwaway network namespace:  unshare -n tools/hexo_guard_test.sh
set -u
G="$(cd "$(dirname "$0")/.." && pwd)/rootfs-overlay/usr/local/sbin/hexoshield-guard"
T=$(mktemp -d); chmod 755 "$T"; mkdir "$T/w"; chmod 777 "$T/w"; fail=0
ip link set lo up
ip link add v0 type veth peer name v1; ip addr add 10.9.0.1/24 dev v0; ip link set v0 up; ip link set v1 up
send() { setpriv --reuid=$1 --regid=$1 --clear-groups python3 -c "import socket;socket.socket(2,2).sendto(b'x',('10.9.0.2',9))" 2>/dev/null; }
ok() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
printf '#!/bin/bash\n# saaros test sample\nwhile :; do sleep 1; done\n' > "$T/w/bad.sh"; chmod 755 "$T/w/bad.sh"; chown 65534:65534 "$T/w/bad.sh"
echo harmless > "$T/w/good.txt"; chown 65534:65534 "$T/w/good.txt"
echo "$(md5sum < "$T/w/bad.sh" | cut -d' ' -f1):$(stat -c %s "$T/w/bad.sh"):SaarOS.Test" > "$T/db.hdb"
setpriv --reuid=65534 --regid=65534 --clear-groups bash "$T/w/bad.sh" & P=$!; sleep 1
HEXO_WATCH="$T/w" HEXO_RUN="$T/run" HEXO_DB="$T/db.hdb" "$G" once
sleep 0.5
ok "malware process killed" '! kill -0 $P 2>/dev/null'
ok "file locked" '[ "$(stat -c %a "$T/w/bad.sh")" = 0 ]'
ok "clean file untouched" '[ "$(stat -c %a "$T/w/good.txt")" != 0 ]'
ok "network lock for that user" 'nft list table inet hexoshield_lock 2>/dev/null | grep -q "skuid 65534 "'
ok "malware user cannot send data" '! send 65534'
ok "root can still send (updates)" 'send 0'
HEXO_RUN="$T/run" "$G" unlock >/dev/null
ok "user can send after unlock" 'send 65534'
ok "unlock removes lock" '! nft list table inet hexoshield_lock >/dev/null 2>&1'
rm -rf "$T"; exit $fail
