# run_bench.ps1 - Atlanage (AT-V1 -exe) vs native C (gcc -O2) benchmark
# and "2>&1" would wrap that into terminating NativeCommandError records.
$ErrorActionPreference = "Continue"

$root = "W:\ARTI_Language Actuators New_age(atlanage)"
$dir  = "$root\perf_test"
$atv1 = "$root\AT-V1.exe"

# MinGW toolchain on PATH (same one the compiler uses)
$env:PATH = "C:\Users\31243\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin;" + $env:PATH

Set-Location $dir

# 1. compile AT benchmark via -exe, 3 runs
$compileMs = @()
for ($i = 0; $i -lt 3; $i++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $atv1 -exe bench_atv1.at 1>$null 2>$null
    $sw.Stop()
    if ($LASTEXITCODE -ne 0) { Write-Host "AT-V1 -exe compile FAILED (exit $LASTEXITCODE)" -ForegroundColor Red; exit 1 }
    $compileMs += $sw.Elapsed.TotalMilliseconds
}
$atCompile = [math]::Round(($compileMs | Measure-Object -Average).Average, 0)
$atSize = (Get-Item bench_atv1.exe).Length

# 2. compile C baseline
$sw = [System.Diagnostics.Stopwatch]::StartNew()
& gcc -O2 -o bench_c.exe bench_c.c
if (-not $?) { Write-Host "gcc compile FAILED" -ForegroundColor Red; exit 1 }
$sw.Stop()
$cCompile = [math]::Round($sw.Elapsed.TotalMilliseconds, 0)
$cSize = (Get-Item bench_c.exe).Length

# 3. run each exe 3 times, average per-workload timings
function Get-Perf([string]$exe) {
    $results = @{}
    for ($r = 0; $r -lt 3; $r++) {
        $out = & .\$exe 2>&1 | Out-String
        foreach ($line in ($out -split "`r?`n")) {
            if ($line -match '^PERF\s+(\w+)=(\d+\.?\d*)') {
                $name = $Matches[1]
                $val = [double]$Matches[2]
                if (-not $results.ContainsKey($name)) { $results[$name] = @() }
                $results[$name] += $val
            }
        }
    }
    return $results
}

$at = Get-Perf "bench_atv1.exe"
$c  = Get-Perf "bench_c.exe"

# 4. report
$labels = @{
    fib32      = "fib(32) recursion"
    sum1e7     = "int loop 1e7"
    mulmod1e6  = "mul+mod 1e6"
    dbladd1e6  = "double add 1e6"
    branch1e7  = "branch 1e7"
    call1e6    = "empty call 1e6"
    concat3e4  = "str concat 3e4"
    list1e5    = "list add+walk 1e5"
    dict1e4    = "dict insert+find 1e4"
    nest250k   = "nested loop 250k"
}
$names = @("fib32","sum1e7","mulmod1e6","dbladd1e6","branch1e7","call1e6","concat3e4","list1e5","dict1e4","nest250k")

Write-Host ""
Write-Host "===== Atlanage vs native C (gcc -O2) =====" -ForegroundColor Yellow
Write-Host ("AT-V1 -exe compile: {0} ms (avg of 3) | exe {1} bytes" -f $atCompile, $atSize)
Write-Host ("gcc -O2 compile:    {0} ms               | exe {1} bytes" -f $cCompile, $cSize)
Write-Host ""
Write-Host ("Workload".PadRight(24) + "AT(ms)".PadLeft(9) + "C(ms)".PadLeft(9) + "AT/C".PadLeft(9))
Write-Host ("-" * 51)
foreach ($n in $names) {
    if (-not $at.ContainsKey($n)) { Write-Host ("{0}: no PERF line captured" -f $n) -ForegroundColor Red; continue }
    $atAvg = [math]::Round(($at[$n] | Measure-Object -Average).Average, 1)
    $row = $labels[$n].PadRight(24) + $atAvg.ToString().PadLeft(9)
    if ($c.ContainsKey($n)) {
        $cAvg = [math]::Round(($c[$n] | Measure-Object -Average).Average, 1)
        $ratio = [math]::Round($atAvg / [math]::Max($cAvg, 1), 1).ToString() + "x"
        $row += $cAvg.ToString().PadLeft(9) + $ratio.PadLeft(9)
    } else {
        $row += "(AT only)".PadLeft(9) + "".PadLeft(9)
    }
    Write-Host $row
}
Write-Host ""
