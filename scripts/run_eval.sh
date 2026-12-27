#!/bin/bash
# Baseline vs predictive, 5 runs each
cd "$(dirname "$0")/.." || exit 1
BIN=build/predictive_os
[ -x "$BIN" ] || { echo "Build the project first"; exit 1; }
RUNS=${RUNS:-5}
OUT=results.csv
echo "mode,run,seconds,major_faults,pressure_ms" > $OUT

faults()   { awk '$1=="pgmajfault"{print $2}' /proc/vmstat; }
pressure() { awk -F'total=' '/^some/{print $2}' /proc/pressure/memory 2>/dev/null || echo 0; }

workload() {   # use 60% of available memory, touch every page 5 times
python3 - <<'PY'
avail = int([l for l in open('/proc/meminfo') if l.startswith('MemAvailable')][0].split()[1]) * 1024
block = bytearray(int(avail * 0.6))
for _ in range(5):
    for i in range(0, len(block), 4096):
        block[i] = 1
PY
}

for mode in baseline predictive; do
  flag=""; [ $mode = baseline ] && flag="--no-policy"
  for run in $(seq 1 $RUNS); do
    $BIN $flag > /dev/null & pid=$!
    sleep 12
    f0=$(faults); p0=$(pressure); t0=$(date +%s.%N)
    workload
    t1=$(date +%s.%N); f1=$(faults); p1=$(pressure)
    kill -TERM $pid; wait $pid
    secs=$(awk "BEGIN{printf \"%.2f\", $t1-$t0}")
    pms=$(awk "BEGIN{printf \"%.1f\", (${p1:-0}-${p0:-0})/1000}")
    echo "$mode,$run,$secs,$((f1-f0)),$pms" | tee -a $OUT
    sleep 5
  done
done

echo; echo "Median values:"
for mode in baseline predictive; do
  for c in 3:seconds 4:major_faults 5:pressure_ms; do
    m=$(grep "^$mode," $OUT | cut -d, -f${c%:*} | sort -n | awk '{a[NR]=$1} END{print a[int((NR+1)/2)]}')
    echo "$mode ${c#*:} = $m"
  done
done
