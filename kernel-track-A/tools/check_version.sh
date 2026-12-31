#!/bin/bash
# The version shown in Settings must equal OS_VERSION (include/kernel.h). Exit 1 on mismatch.
cd "$(dirname "$0")/.." || exit 2
v=$(sed -n 's/^#define OS_VERSION "\(.*\)"/\1/p' include/kernel.h)
grep -q "version $v (64-bit)" user/settings.c && echo "version consistent: $v" || { echo "Settings shows a different version than OS_VERSION=$v" >&2; exit 1; }
