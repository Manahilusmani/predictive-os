#!/bin/bash
# Cold vs preloaded launch time. Server pehle se chalta hona chahiye.
RUNS=10
APP=/usr/local/bin/bigapp
URL=http://localhost:8080/api
median() { sort -n | awk '{a[NR]=$1} END{print (NR%2) ? a[(NR+1)/2] : (a[NR/2]+a[NR/2+1])/2}'; }
now() { date +%s%N; }
drop() { sudo sh -c 'sync; echo 3 > /proc/sys/vm/drop_caches'; cat /dev/null; date > /dev/null; sleep 2; }
timed() { s=$(now); cat $APP > /dev/null; e=$(now); echo $(( (e-s)/1000000 )); }

[ -x $APP ] || { echo "$APP nahi mila"; exit 1; }
curl -sf $URL/metrics > /dev/null || { echo "Server nahi chal raha"; exit 1; }
sudo -v || exit 1
: > cold_big.txt
: > warm_big.txt

for i in $(seq $RUNS); do
  drop
  timed >> cold_big.txt

  drop
  reply=$(curl -s "$URL/preload?app=bigapp")
  case "$reply" in
    *'"ok":true'*) ;;
    *) echo "Preload fail: $reply"; exit 1 ;;
  esac
  sleep 2
  command -v fincore > /dev/null && fincore $APP | tail -1
  timed >> warm_big.txt
  curl -s "$URL/launch?app=bigapp" > /dev/null
  echo "run $i: cold=$(tail -1 cold_big.txt) ms preloaded=$(tail -1 warm_big.txt) ms"
done

{
  echo "Runs: $RUNS, file size: $(du -h $APP | cut -f1)"
  echo "Cold (ms):      $(tr '\n' ' ' < cold_big.txt)"
  echo "Preloaded (ms): $(tr '\n' ' ' < warm_big.txt)"
  echo "Median cold:      $(median < cold_big.txt) ms"
  echo "Median preloaded: $(median < warm_big.txt) ms"
} | tee results.txt
