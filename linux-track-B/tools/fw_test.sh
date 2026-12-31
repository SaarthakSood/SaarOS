#!/bin/bash
# Runtime test of nftables.conf between two throwaway network namespaces. Needs root, nft, iproute2.
set -u
CONF="$(cd "$(dirname "$0")/.." && pwd)/rootfs-overlay/etc/nftables.conf"
A=fwA$$ B=fwB$$; trap 'ip netns del $A; ip netns del $B' EXIT
ip netns add $A; ip netns add $B
ip link add v0 netns $A type veth peer name v1 netns $B
for n in "$A v0 1" "$B v1 2"; do set -- $n; ip -n $1 addr add 10.9.0.$3/24 dev $2; ip -n $1 link set $2 up; ip -n $1 link set lo up; done
ip netns exec $A nft -f "$CONF" || exit 1
fail=0
tcp() {  # from to ip port expected(open|blocked)
  ip netns exec $2 python3 -c "import socket;s=socket.socket();s.setsockopt(1,2,1);s.bind(('$3',$4));s.listen();s.settimeout(3);s.accept()" 2>/dev/null & L=$!; sleep 0.3
  if ip netns exec $1 python3 -c "import socket;socket.create_connection(('$3',$4),1)" 2>/dev/null; then r=open; else r=blocked; fi
  kill $L 2>/dev/null; wait $L 2>/dev/null
  if [ $r = $5 ]; then echo "PASS tcp $3:$4 $r"; else echo "FAIL tcp $3:$4 $r"; fail=1; fi
}
for p in 80 443 22 587 993 631; do tcp $A $B 10.9.0.2 $p open; done
for p in 25 23 445 4444; do tcp $A $B 10.9.0.2 $p open; done
for p in 22 80 4444; do tcp $B $A 10.9.0.1 $p blocked; done
exit $fail
