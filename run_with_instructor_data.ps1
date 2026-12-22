# Runs the serial program on the instructor's dataset (generate_smogcast_dataset.py output).
# Step 1: put sir's generate_smogcast_dataset.py in this folder (or edit ROWS/COLS in it for a bigger grid).
# Step 2: powershell -ExecutionPolicy Bypass -File .\run_with_instructor_data.ps1
$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot
if (-not (Test-Path "SmogCast_Dataset\metadata.json")) {
    Write-Host "Generating dataset with python..."
    & python generate_smogcast_dataset.py
    if ($LASTEXITCODE -ne 0) { Write-Host "python failed - install Python or run the generator by hand"; exit 1 }
}
& g++ -O2 -std=c++14 -ffp-contract=off -Wall -Wextra serial.cpp -o serial
if ($LASTEXITCODE -ne 0) { Write-Host "BUILD FAILED"; exit 1 }
$log = "data_run_results.txt"
"=== serial on instructor dataset, $(Get-Date) ===" | Out-File $log
Get-Content "SmogCast_Dataset\metadata.json" | Out-File $log -Append
for ($i = 1; $i -le 5; $i++) {
    "--- run $i (16 members) ---" | Out-File $log -Append
    & .\serial.exe --data SmogCast_Dataset --members 16 --out out_data | Tee-Object -FilePath $log -Append
}
Write-Host "Done. Send me $log"
