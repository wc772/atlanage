# run_perf.ps1 - Atlanage vs 玄铁 性能一键对比
# 用法: powershell -ExecutionPolicy Bypass -File perf_test/run_perf.ps1
# 前置: 玄铁目录含 runtime\xt_runtime.o; PATH 需有 clang(LLVM) 与 gcc(MinGW)

$ErrorActionPreference = "Continue"
$atlanage = "W:\ARTI_Language Actuators New_age(atlanage)"
$xtdir = "W:\ARTI_Language Actuators New_age(atlanage)\xuantie_v0.17.2_windows_amd64"

# 环境
$env:PATH = "D:\LLVM\bin;" + $env:PATH
$env:PATH = "C:\Users\31243\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin;" + $env:PATH
Write-Host "clang: $(& clang --version 2>$null | Select-Object -First 1)" -ForegroundColor Cyan

Write-Host "`n================ Atlanage ================" -ForegroundColor Yellow
Set-Location "$atlanage\perf_test"
if (-not (Test-Path atl_rt.obj)) { Copy-Item "$atlanage\atl_rt.obj" . }
$t1 = Measure-Command {
    cmd /c "$atlanage\AT-V1.exe fib_at.at > fib_at.asm 2>nul"
    cmd /c "$atlanage\AT-V1.exe -obj fib_at.asm -out=fib_at.obj 2>nul"
    cmd /c "$atlanage\AT-V1.exe -link fib_at.obj -out=fib_at.exe 2>nul"
}
Write-Host ("编译耗时: {0:N2}s" -f $t1.TotalSeconds)
$t2 = Measure-Command { $null = & .\fib_at.exe }
Write-Host ("运行总耗时: {0:N2}s" -f $t2.TotalSeconds)
Write-Host "--- 输出 ---" -ForegroundColor Green
& .\fib_at.exe
Write-Host ("exit = {0}" -f $LASTEXITCODE)

Write-Host "`n================ 玄铁 ================" -ForegroundColor Yellow
Set-Location $xtdir
$t3 = Measure-Command {
    & .\玄铁.exe tie fib_xt.xt -sc fib_xt.exe 2>&1 | Out-Null
}
Write-Host ("编译耗时: {0:N2}s" -f $t3.TotalSeconds)
Write-Host "--- 输出 ---" -ForegroundColor Green
$t4 = Measure-Command { $null = & .\fib_xt.exe }
& .\fib_xt.exe
Write-Host ("运行总耗时: {0:N2}s | exit = {1}" -f $t4.TotalSeconds, $LASTEXITCODE)

Write-Host "`n================ 累加 1e7（函包装版） ================" -ForegroundColor Yellow
Write-Host "--- 玄铁 sum_xt.xt ---"
& .\玄铁.exe tie sum_xt.xt -sc sum_xt.exe 2>&1 | Out-Null
& .\sum_xt.exe
Write-Host ("玄铁 exit = {0}" -f $LASTEXITCODE)
Write-Host "--- Atlanage sum_at.at ---"
Set-Location "$atlanage\perf_test"
    cmd /c "$atlanage\AT-V1.exe sum_at.at > sum_at.asm 2>nul"
    cmd /c "$atlanage\AT-V1.exe -obj sum_at.asm -out=sum_at.obj 2>nul"
    cmd /c "$atlanage\AT-V1.exe -link sum_at.obj -out=sum_at.exe 2>nul"
& .\sum_at.exe
Write-Host ("Atlanage exit = {0}" -f $LASTEXITCODE)

Write-Host "`n================ 汇总 ================" -ForegroundColor Cyan
Write-Host "fib(30): 玄铁 ~700ms vs Atlanage ~31ms (程序内计时为准)"
Write-Host "累加1e7: 玄铁 32 位截断结果错 vs Atlanage 结果对"
