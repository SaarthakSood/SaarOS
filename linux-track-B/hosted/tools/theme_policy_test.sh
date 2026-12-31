#!/bin/bash
# Tests for saaros-theme-policy (test build: request build/tp/request -> build/tp/managed/saaros-theme.json). Real exit codes are checked.
BIN=$1; cd "$(dirname "$0")/.."; T=build/tp; ok=0; bad=0
t() { if [ "$2" = "$3" ]; then ok=$((ok+1)); else bad=$((bad+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
rm -rf $T; mkdir -p $T
printf 'SAART-POLICY1 #3aa0ff\n' > $T/request; ./$BIN 2>/dev/null; t "valid request exits 0" $? 0
t "json written" "$(tr -d ' \n' < $T/managed/saaros-theme.json)" '{"BrowserThemeColor":"#3aa0ff","BrowserColorScheme":"dark"}'
t "file mode 0644" "$(stat -c %a $T/managed/saaros-theme.json)" 644
t "no temp files left" "$(ls -A $T/managed | grep -c '^\.saaros')" 0
cp $T/managed/saaros-theme.json $T/before.json
for bad_req in 'SAART-POLICY1 #3AA0FF\n' 'SAART-POLICY1 #3aa0f\n' 'SAART-POLICY1 #3aa0ffx\n' 'SAART-POLICY1 3aa0ff00\n' 'SAART-POLICY2 #3aa0ff\n' 'SAART-POLICY1 #3aa0ff\nSAART-POLICY1 #000000\n' 'SAART-POLICY1 #3aa0f"\n' '../../etc/passwd\n' ''; do
  printf "$bad_req" > $T/request; ./$BIN 2>/dev/null; rc=$?; [ $rc -ne 0 ] && r=reject || r=ACCEPTED; t "reject [$bad_req]" $r reject
  t "policy untouched after reject" "$(cmp -s $T/before.json $T/managed/saaros-theme.json && echo same || echo changed)" same
done
rm -f $T/request; ln -s /etc/passwd $T/request; ./$BIN 2>/dev/null; [ $? -ne 0 ] && r=reject || r=ACCEPTED; t "symlink request refused" $r reject
rm -f $T/request; ./$BIN 2>/dev/null; [ $? -ne 0 ] && r=reject || r=ACCEPTED; t "missing request refused" $r reject
echo "theme-policy: $ok passed, $bad failed"; [ $bad -eq 0 ]
