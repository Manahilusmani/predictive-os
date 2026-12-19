#!/bin/bash
RUNS=5
median() { sort -n | awk '{a[NR]=$1} END{print a[int((NR+1)/2)]}'; }
now() { date +%s%N; }

echo "== COLD read (ms) =="
for i in $(seq $RUNS); do
  sudo sh -c 'sync; echo 3 > /proc/sys/vm/drop_caches'
  s=$(now); cat /usr/local/bin/bigapp > /dev/null; e=$(now)
  echo $(( (e-s)/1000000 ))
done | tee cold_big.txt

echo "== PRELOADED read (ms) =="
for i in $(seq $RUNS); do
  sudo sh -c 'sync; echo 3 > /proc/sys/vm/drop_caches'
  curl -s "localhost:8080/api/preload?app=bigapp" > /dev/null
  sleep 2
  s=$(now); cat /usr/local/bin/bigapp > /dev/null; e=$(now)
  echo $(( (e-s)/1000000 ))
  curl -s "localhost:8080/api/launch?app=bigapp" > /dev/null
done | tee warm_big.txt

echo "Median cold:      $(median < cold_big.txt) ms"
echo "Median preloaded: $(median < warm_big.txt) ms"
