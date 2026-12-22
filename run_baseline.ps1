# Windows PowerShell version of run_baseline.sh
# Records hardware + compiler details and times the serial program several times.
# Run from inside the 03_Serial_Baseline folder:
#   powershell -ExecutionPolicy Bypass -File .\run_baseline.ps1
# Optional: $env:REPS = 3 before running to use 3 repetitions instead of 5.
# Optional: $env:WITH_L = 1 also times tier L with 1 member (validates the performance model).
# Output: baseline_results.txt

$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot
$reps = 5
if ($env:REPS) { $reps = [int]$env:REPS }
$out = "baseline_results.txt"

Write-Host "Compiling..."
& g++ -O2 -std=c++14 -ffp-contract=off -Wall -Wextra serial.cpp -o serial
if ($LASTEXITCODE -ne 0) { Write-Host "BUILD FAILED"; exit 1 }

$lines = @()
$lines += "=== SmogCast serial baseline measurements ==="
$lines += "date      : $(Get-Date)"
$lines += "--- hardware ---"
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$lines += "CPU          : $($cpu.Name)"
$lines += "cores        : $($cpu.NumberOfCores) physical, $($cpu.NumberOfLogicalProcessors) logical"
$ram = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory
$lines += ("RAM          : {0:N1} GB" -f ($ram / 1GB))
$gpu = (Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name }) -join "; "
$lines += "GPU          : $gpu"
$lines += "OS           : $((Get-CimInstance Win32_OperatingSystem).Caption)"
$lines += "--- compiler ---"
$lines += (& g++ --version | Select-Object -First 1)
$lines += "compile command: g++ -O2 -std=c++14 -ffp-contract=off -Wall -Wextra serial.cpp -o serial"
$lines += "--- self test ---"
$lines += (& .\serial.exe --selftest)
$lines += ""
$lines | Tee-Object -FilePath $out | Out-Host

function Get-Val($text, $pattern) {
    $m = [regex]::Match($text, $pattern)
    if ($m.Success) { return [double]$m.Groups[1].Value } else { return [double]::NaN }
}

$plan = @(@{tier="S"; members=16; reps=$reps}, @{tier="M"; members=2; reps=$reps})
# Optional validation of the performance model: $env:WITH_L = 1 adds tier L (1 member, 2 runs, a few minutes each)
if ($env:WITH_L) { $plan += @{tier="L"; members=1; reps=2} }
foreach ($p in $plan) {
    $t = $p.tier; $m = $p.members; $n = $p.reps
    $hdr = "=== tier $t, $m members, 48 h, $n runs ==="
    $hdr | Tee-Object -FilePath $out -Append | Out-Host
    $totals = @(); $last = ""
    for ($r = 1; $r -le $n; $r++) {
        $res = (& .\serial.exe --tier $t --members $m --out "out_$t") -join "`n"
        $tot = Get-Val $res "TOTAL wall time\s*:\s*([0-9.]+)"
        $stn = Get-Val $res "time stencil\s*:\s*([0-9.]+)"
        $sts = Get-Val $res "time hourly stats\s*:\s*([0-9.]+)"
        $line = "run ${r}: total=${tot}s stencil=${stn}s stats=${sts}s"
        $line | Tee-Object -FilePath $out -Append | Out-Host
        $totals += $tot; $last = $res
    }
    $mean = ($totals | Measure-Object -Average).Average
    $min = ($totals | Measure-Object -Minimum).Minimum
    $ss = 0.0; foreach ($x in $totals) { $ss += [math]::Pow($x - $mean, 2) }
    $sd = 0.0; if ($totals.Count -gt 1) { $sd = [math]::Sqrt($ss / ($totals.Count - 1)) }
    $sum = "tier $t TOTAL: min={0:N4} s  mean={1:N4} s  std={2:N4} s" -f $min, $mean, $sd
    $sum | Tee-Object -FilePath $out -Append | Out-Host
    "--- breakdown of last run ---" | Tee-Object -FilePath $out -Append | Out-Host
    $last | Tee-Object -FilePath $out -Append | Out-Host
    "" | Tee-Object -FilePath $out -Append | Out-Host
}
Write-Host "Results saved in $out"
