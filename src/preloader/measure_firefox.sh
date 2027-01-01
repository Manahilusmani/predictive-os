#!/bin/bash
# Cold vs preloaded Firefox start time (headless start, one blank page, then exit)
RUNS=10
URL="http://localhost:8080"
SHOT="$HOME/ff_shot.png"
cd "$(dirname "$0")" || exit 1

curl -s "$URL/api/metrics" >/dev/null || { echo "Server is down. Start the server in Terminal 1 first."; exit 1; }
pgrep -x firefox >/dev/null && { echo "Firefox is open. Close all Firefox windows."; exit 1; }
sudo -v || exit 1

launch() {   # sets MS
    rm -f "$SHOT"
    local start=$(date +%s%N)
    timeout 90 firefox --headless --screenshot "$SHOT" about:blank >/dev/null 2>&1
    local end=$(date +%s%N)
    [ -s "$SHOT" ] || { echo "Firefox did not start. Script stopped."; exit 1; }
    MS=$(( (end - start) / 1000000 ))
}
drop() { sync; echo 3 | sudo tee /proc/sys/vm/drop_caches >/dev/null; sleep 3; }
median() { printf '%s\n' "$@" | sort -n | awk '{a[NR]=$1} END {print (NR%2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}'; }

echo "Warm-up run (not counted)..."
launch
COLD=(); PRE=()
for i in $(seq 1 $RUNS); do
    drop; launch; COLD+=($MS)
    drop
    R=$(curl -s "$URL/api/preload?app=firefox")
    echo "$R" | grep -q '"ok":true' || { echo "Preload failed: $R"; exit 1; }
    sleep 2; launch; PRE+=($MS)
    echo "Run $i: cold ${COLD[-1]} ms, preloaded ${PRE[-1]} ms"
done
rm -f "$SHOT"
{
    echo "Firefox headless start, runs: $RUNS"
    echo "Cold (ms):      ${COLD[*]}"
    echo "Preloaded (ms): ${PRE[*]}"
    echo "Median cold:      $(median "${COLD[@]}") ms"
    echo "Median preloaded: $(median "${PRE[@]}") ms"
} | tee results_firefox.txt
