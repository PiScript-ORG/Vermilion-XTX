#!/bin/bash
# host test of the end of bringup_navi31.sh (watchdog cancel check), extracted; killall / pgrep stubbed (never the real ones)
set -u
S=${S:-$(cd "$(dirname "$0")/../../.." && pwd)/tools/phxctl/bringup_navi31.sh}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/bin"
sed -n '/^\$SUDO \/usr\/bin\/killall shutdown/,$p' "$S" | sed "s|/usr/bin/killall|$T/bin/killall|" > "$T/tail.sh"
printf '#!/bin/sh\nexit 0\n' > "$T/bin/killall"
cat > "$T/bin/pgrep" <<'P'
#!/bin/sh
n=$(cat "$PG_STATE" 2>/dev/null || echo 0); echo $((n + 1)) > "$PG_STATE"
[ "$n" -lt "${PG_ALIVE:-0}" ] && { echo 123; exit 0; }; exit 1
P
chmod +x "$T/bin/"*; export PATH="$T/bin:$PATH" SUDO="" PG_STATE="$T/pg"
pass=0; fail=0; chk(){ if [ "$2" = "$3" ]; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL $1: got '$2' want '$3'"; fi; }
rm -f "$T/pg"; out=$(PG_ALIVE=2 bash "$T/tail.sh"); chk slow_exit "$?:$(echo "$out" | tail -1 | cut -c1-18)" "0:watchdog cancelled"
rm -f "$T/pg"; out=$(PG_ALIVE=999 bash "$T/tail.sh"); chk never_exits "$?:$(echo "$out" | tail -1 | cut -c1-22)" "1:watchdog NOT cancelled"
rm -f "$T/pg"; out=$(PG_ALIVE=0 bash "$T/tail.sh"); chk gone "$?:$(echo "$out" | tail -1)" "0:watchdog cancelled rc=0"
echo "watchdog_tail_test: $pass passed, $fail failed"; [ $fail = 0 ]
