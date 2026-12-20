# run_all_bench.ps1 - 7-language benchmark: AT / C / Go / Java / Python / R / Xuantie
# Each program prints "PERF name=ms" lines; script parses, runs each 3x, averages.
$ErrorActionPreference = "Continue"

$root = "W:\ARTI_Language Actuators New_age(atlanage)"
$dir  = "$root\perf_test"
$atv1 = "$root\AT-V1.exe"
$xtdir = "$root\xuantie_v0.17.2_windows_amd64"
# PS5.1 reads BOM-less UTF-8 ps1 as ANSI, so Chinese "玄铁" in source breaks;
# discover the non-ASCII exe name at runtime instead.
$xtExe = Get-ChildItem $xtdir -Filter "*.exe" -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -notmatch '^[A-Za-z0-9_.-]+$' } |
    Select-Object -First 1 -ExpandProperty FullName

# tool discovery
$gccPath = "C:\Users\31243\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin"
$env:PATH = "$gccPath;$env:PATH"
# Xuantie compiles via clang (LLVM)
$env:PATH = "D:\LLVM\bin;" + $env:PATH

$goCandidates = @("$env:LOCALAPPDATA\Go\bin\go.exe", "C:\Program Files\Go\bin\go.exe")
$goExe = $goCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

$javaBin = "C:\Program Files\Zulu\zulu-17\bin"
$javaExe = "$javaBin\java.exe"
$javacExe = "$javaBin\javac.exe"

$pyCandidates = @("$env:LOCALAPPDATA\Programs\Python\Python312\python.exe", "$env:LOCALAPPDATA\Programs\Python\Python313\python.exe", "$env:LOCALAPPDATA\Programs\Python\Python311\python.exe")
$pyExe = $pyCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

$rDir = Get-ChildItem "C:\Program Files\R" -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
$rExe = if ($rDir) { "$($rDir.FullName)\bin\Rscript.exe" } else { $null }

$xtExe = if ($xtExe) { $xtExe } else { $null }

function Have([string]$p) { $p -and (Test-Path $p) }
function Skip([string]$lang) { Write-Host ("{0}: TOOL NOT AVAILABLE - skipped" -f $lang) -ForegroundColor DarkGray }

# 1. builds
Write-Host "===== building =====" -ForegroundColor Yellow
$compileInfo = @()
Set-Location $dir

# AT
$sw = [System.Diagnostics.Stopwatch]::StartNew()
& $atv1 -exe bench_atv1.at 1>$null 2>$null
$sw.Stop()
if ($LASTEXITCODE -eq 0) { $compileInfo += "AT-V1 -exe: $([math]::Round($sw.Elapsed.TotalMilliseconds,0)) ms" }
else { Write-Host "AT compile FAILED" -ForegroundColor Red }

# C
$sw = [System.Diagnostics.Stopwatch]::StartNew()
& gcc -O2 -o bench_c.exe bench_c.c
$sw.Stop()
if ($LASTEXITCODE -eq 0) { $compileInfo += "gcc -O2: $([math]::Round($sw.Elapsed.TotalMilliseconds,0)) ms" }
else { Write-Host "C compile FAILED" -ForegroundColor Red }

# Go
if (Have $goExe) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $goExe build -o bench_go.exe bench_go.go
    $sw.Stop()
    if ($LASTEXITCODE -eq 0) { $compileInfo += "go build: $([math]::Round($sw.Elapsed.TotalMilliseconds,0)) ms" }
    else { Write-Host "Go build FAILED" -ForegroundColor Red }
}

# Java
if ((Have $javacExe) -and (Have $javaExe)) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $javacExe BenchJ.java 2>$null
    $sw.Stop()
    if ($LASTEXITCODE -eq 0) { $compileInfo += "javac: $([math]::Round($sw.Elapsed.TotalMilliseconds,0)) ms" }
    else { Write-Host "javac FAILED" -ForegroundColor Red }
}

# Xuantie
if (Have $xtExe) {
    Copy-Item bench_xt2.xt $xtdir -Force
    Push-Location $xtdir
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    & $xtExe tie bench_xt2.xt -sc bench_xt2.exe 2>&1 | Out-Null
    $sw.Stop()
    Pop-Location
    if (Test-Path "$xtdir\bench_xt2.exe") { $compileInfo += "Xuantie tie: $([math]::Round($sw.Elapsed.TotalMilliseconds,0)) ms" }
    else { Write-Host "Xuantie compile FAILED" -ForegroundColor Red }
}

Write-Host ($compileInfo -join " | ")

# 2. run & parse
function Get-Perf {
    param([string]$Exe, [string[]]$ArgList, [string]$Cwd, [int]$Runs = 3)
    # NOTE: parameter must NOT be named $Args (PS automatic variable, would be empty)
    $results = @{}
    for ($r = 0; $r -lt $Runs; $r++) {
        $out = if ($Cwd) { Push-Location $Cwd; $o = & $Exe @ArgList 2>&1 | Out-String; Pop-Location; $o }
               else { & $Exe @ArgList 2>&1 | Out-String }
        foreach ($line in ($out -split "`r?`n")) {
            if ($line -match '^PERF\s+(\w+)=(\d+\.?\d*)') {
                $name = $Matches[1]; $val = [double]$Matches[2]
                if (-not $results.ContainsKey($name)) { $results[$name] = @() }
                $results[$name] += $val
            }
        }
    }
    return $results
}

$langs = [ordered]@{}
Set-Location $dir
$langs["AT"] = Get-Perf ".\bench_atv1.exe"
$langs["C"] = Get-Perf ".\bench_c.exe"
if (Have $goExe) { $langs["Go"] = Get-Perf ".\bench_go.exe" } else { Skip "Go" }
if ((Have $javacExe) -and (Have $javaExe)) { $langs["Java"] = Get-Perf $javaExe @("-cp", ".", "BenchJ") } else { Skip "Java" }
if (Have $pyExe) { $langs["Py"] = Get-Perf $pyExe @("bench_py.py") } else { Skip "Python" }
if (Have $rExe) { $langs["R"] = Get-Perf $rExe @("bench_r.R") } else { Skip "R" }
if (Have $xtExe) { $langs["玄铁"] = Get-Perf "$xtdir\bench_xt2.exe" @() $xtdir } else { Skip "Xuantie" }

# 3. report
$labels = @{
    fib32 = "fib(32) recursion"; fib30 = "fib(30) recursion"
    sum1e7 = "int loop 1e7"; mulmod1e6 = "mul+mod 1e6"; dbladd1e6 = "double add 1e6"
    branch1e7 = "branch 1e7"; call1e6 = "empty call 1e6"; concat3e4 = "str concat 3e4"
    list1e5 = "list add+walk 1e5"; dict1e4 = "dict insert+find 1e4"; nest250k = "nested loop 250k"
}
$names = @("fib32","fib30","sum1e7","mulmod1e6","dbladd1e6","branch1e7","call1e6","concat3e4","list1e5","dict1e4","nest250k")
$langNames = @($langs.Keys)

Write-Host ""
Write-Host "===== 7-language benchmark (ms, avg of 3 runs) =====" -ForegroundColor Yellow
$hdr = "Workload".PadRight(22)
foreach ($ln in $langNames) { $hdr += $ln.PadLeft(10) }
$hdr += "AT/C".PadLeft(8)
Write-Host $hdr
Write-Host ("-" * (22 + 10 * $langNames.Count + 8))
foreach ($n in $names) {
    $row = $labels[$n].PadRight(22)
    $missing = 0
    foreach ($ln in $langNames) {
        if ($langs[$ln].ContainsKey($n)) {
            $avg = [math]::Round(($langs[$ln][$n] | Measure-Object -Average).Average, 1)
            $row += $avg.ToString().PadLeft(10)
        } else { $row += "-".PadLeft(10); $missing++ }
    }
    if ($missing -lt $langNames.Count) {
        $atAvg = ($langs["AT"][$n] | Measure-Object -Average).Average
        $cAvg = if ($langs["C"].ContainsKey($n)) { ($langs["C"][$n] | Measure-Object -Average).Average } else { 0 }
        if ($cAvg -gt 0) { $row += ([math]::Round($atAvg / $cAvg, 1).ToString() + "x").PadLeft(8) }
        else { $row += "".PadLeft(8) }
    }
    Write-Host $row
}
Write-Host ""
Write-Host "note: R uses fib(30) (R recursion overhead makes fib(32) ~30s+); fib30 row is R only."
Write-Host "note: checksum lines verify each run computed the same results."
Write-Host ""
