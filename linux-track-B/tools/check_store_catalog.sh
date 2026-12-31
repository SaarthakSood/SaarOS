#!/bin/bash
# Run on a build host WITH internet: confirms every app id in the store catalog exists on Flathub. Prints the ids that do not.
# Usage: tools/check_store_catalog.sh [store.tsv]
C=${1:-"$(dirname "$0")/../rootfs-overlay/usr/local/share/saaros/store.tsv"}; bad=0
while IFS=$'\t' read -r id name _; do
  [[ "$id" =~ ^# || -z "$id" ]] && continue
  code=$(curl -s -o /dev/null -w '%{http_code}' --max-time 20 "https://flathub.org/api/v2/appstream/$id")
  if [ "$code" = 200 ]; then echo "ok      $id ($name)"; else echo "MISSING $id ($name) HTTP $code" >&2; bad=1; fi
done < "$C"
exit $bad
