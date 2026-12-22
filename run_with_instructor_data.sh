#!/bin/sh
# Same as run_with_instructor_data.ps1 for Linux/WSL/macOS.
cd "$(dirname "$0")"
[ -f SmogCast_Dataset/metadata.json ] || python3 generate_smogcast_dataset.py || exit 1
g++ -O2 -std=c++14 -ffp-contract=off -Wall -Wextra serial.cpp -o serial || exit 1
LOG=data_run_results.txt; echo "=== serial on instructor dataset, $(date) ===" > $LOG
cat SmogCast_Dataset/metadata.json >> $LOG
for i in 1 2 3 4 5; do echo "--- run $i (16 members) ---" >> $LOG; ./serial --data SmogCast_Dataset --members 16 --out out_data | tee -a $LOG; done
