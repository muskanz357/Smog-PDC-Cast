#!/usr/bin/env bash
# Records hardware + compiler details and times the serial program several times.
# Usage:  ./run_baseline.sh            (tiers S and M, 5 repetitions each)
#         REPS=3 TIERS="S M" MEMBERS_S=16 MEMBERS_M=2 ./run_baseline.sh
# Output: baseline_results.txt  (hardware, compiler, every run, min / mean / std)
set -u
cd "$(dirname "$0")"
REPS=${REPS:-5}
TIERS=${TIERS:-"S M"}
MEMBERS_S=${MEMBERS_S:-16}
MEMBERS_M=${MEMBERS_M:-2}
MEMBERS_L=${MEMBERS_L:-1}
OUT=baseline_results.txt

CXX=${CXX:-g++}
CXXFLAGS="-O2 -std=c++14 -ffp-contract=off -Wall -Wextra"
$CXX $CXXFLAGS serial.cpp -o serial || { echo "build failed"; exit 1; }

{
echo "=== SmogCast serial baseline measurements ==="
echo "date      : $(date)"
echo "--- hardware ---"
case "$(uname -s)" in
  Linux)
    grep -m1 "model name" /proc/cpuinfo
    echo "logical CPUs : $(nproc)"
    grep -m1 "cpu cores" /proc/cpuinfo
    grep MemTotal /proc/meminfo
    command -v nvidia-smi >/dev/null && nvidia-smi --query-gpu=name,memory.total --format=csv,noheader || echo "GPU: none detected"
    ;;
  Darwin)
    sysctl -n machdep.cpu.brand_string
    echo "logical CPUs : $(sysctl -n hw.logicalcpu)   physical: $(sysctl -n hw.physicalcpu)"
    echo "RAM bytes    : $(sysctl -n hw.memsize)"
    ;;
  *)
    echo "(unknown OS - write CPU model, cores and RAM by hand)"
    ;;
esac
echo "--- compiler ---"
$CXX --version | head -1
echo "compile command: $CXX $CXXFLAGS serial.cpp -o serial"
echo "--- self test ---"
./serial --selftest
echo
} | tee "$OUT"

for T in $TIERS; do
  eval "M=\${MEMBERS_$T:-1}"
  echo "=== tier $T, $M members, 48 h, $REPS runs ===" | tee -a "$OUT"
  TOT=(); STN=(); IO=()
  for r in $(seq 1 "$REPS"); do
    RES=$(./serial --tier "$T" --members "$M" --out "out_$T")
    t=$(echo "$RES" | awk '/TOTAL wall time/{print $5}')
    s=$(echo "$RES" | awk '/time stencil/{print $4}')
    h=$(echo "$RES" | awk '/time hourly stats/{print $5}')
    echo "run $r: total=${t}s stencil=${s}s stats=${h}s" | tee -a "$OUT"
    TOT+=("$t"); STN+=("$s")
    LAST="$RES"
  done
  printf '%s\n' "${TOT[@]}" | awk -v tier="$T" '{a[NR]=$1; s+=$1} END{n=NR; m=s/n; for(i=1;i<=n;i++){v+=(a[i]-m)^2; if(i==1||a[i]<mn)mn=a[i]} sd=(n>1)?sqrt(v/(n-1)):0; printf "tier %s TOTAL: min=%.4f s  mean=%.4f s  std=%.4f s\n", tier, mn, m, sd}' | tee -a "$OUT"
  echo "--- breakdown of last run ---" | tee -a "$OUT"
  echo "$LAST" | tee -a "$OUT"
  echo | tee -a "$OUT"
done
echo "Results saved in $OUT"
