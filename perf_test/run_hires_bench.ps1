# run_hires_bench.ps1 - 高分辨率基准: AT(放大版) vs C(gcc -O2), 内部+外部双计时
# 背景: atl_millis 基于 GetTickCount64, 实际分辨率 ~15.6ms, 快速负载会测成 0
$ErrorActionPreference = "Continue"

$root = "W:\ARTI_Language Actuators New_age(atlanage)"
$dir  = "$root\perf_test"
$atv1 = "$root\AT-V1.exe"
$env:PATH = "C:\Users\31243\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin;" + $env:PATH

Set-Location $dir

# compile
$sw = [System.Diagnostics.Stopwatch]::StartNew()
& $atv1 -exe bench_hires.at 1>$null 2>$null
if ($LASTEXITCODE -ne 0) { Write-Host "AT compile FAILED ($LASTEXITCODE)" -ForegroundColor Red; exit 1 }
$sw.Stop()
$atCompile = [math]::Round($sw.Elapsed.TotalMilliseconds, 0)

$sw = [System.Diagnostics.Stopwatch]::StartNew()
& gcc -O2 -o bench_hires_c.exe bench_hires.c
if ($LASTEXITCODE -ne 0) { Write-Host "C compile FAILED" -ForegroundColor Red; exit 1 }
$sw.Stop()
$cCompile = [math]::Round($sw.Elapsed.TotalMilliseconds, 0)

Write-Host ("编译: AT-V1 -exe {0} ms | gcc -O2 {1} ms" -f $atCompile, $cCompile)

# run & parse (3 次取平均, 内部 PERF + 外部总耗时)
function Get-Perf([string]$exe, [ref]$wallOut) {
    $results = @{}
    $walls = @()
    for ($r = 0; $r -lt 3; $r++) {
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $out = & .\$exe 2>&1 | Out-String
        $sw.Stop()
        $walls += $sw.Elapsed.TotalMilliseconds
        foreach ($line in ($out -split "`r?`n")) {
            if ($line -match '^PERF\s+(\w+)=(\d+\.?\d*)') {
                $name = $Matches[1]; $val = [double]$Matches[2]
                if (-not $results.ContainsKey($name)) { $results[$name] = @() }
                $results[$name] += $val
            }
        }
    }
    $wallOut.Value = [math]::Round(($walls | Measure-Object -Average).Average, 1)
    return $results
}

$atWall = 0.0; $cWall = 0.0
$at = Get-Perf "bench_hires.exe" ([ref]$atWall)
$c  = Get-Perf "bench_hires_c.exe" ([ref]$cWall)

Write-Host ""
Write-Host "===== 高分辨率基准 (放大版, 3 次平均) =====" -ForegroundColor Yellow
Write-Host ("外部总耗时(含进程启动): AT {0} ms | C {1} ms" -f $atWall, $cWall)
Write-Host ""
Write-Host ("Workload".PadRight(20) + "AT(ms)".PadLeft(9) + "C(ms)".PadLeft(9) + "AT/C".PadLeft(9))
Write-Host ("-" * 47)
$names = @("fib34","sum5e7","mulmod5e6","dbladd1e7","branch5e7","call1e7","concat3e5","list5e5","dict1e5","nest4M")
$labels = @{
    fib34="fib(34) recursion"; sum5e7="int loop 5e7"; mulmod5e6="mul+mod 5e6"; dbladd1e7="double add 1e7"
    branch5e7="branch 5e7"; call1e7="empty call 1e7"; concat3e5="str concat 3e5"; list5e5="list add+walk 5e5"
    dict1e5="dict insert+find 1e5"; nest4M="nested loop 4M"
}
foreach ($n in $names) {
    if (-not $at.ContainsKey($n)) { Write-Host ("{0}: no PERF line" -f $n) -ForegroundColor Red; continue }
    $aAvg = [math]::Round(($at[$n] | Measure-Object -Average).Average, 1)
    $row = $labels[$n].PadRight(20) + $aAvg.ToString().PadLeft(9)
    if ($c.ContainsKey($n)) {
        $cAvg = [math]::Round(($c[$n] | Measure-Object -Average).Average, 1)
        $ratio = [math]::Round($aAvg / [math]::Max($cAvg, 0.5), 1).ToString() + "x"
        $row += $cAvg.ToString().PadLeft(9) + $ratio.PadLeft(9)
    }
    Write-Host $row
}
Write-Host ""
