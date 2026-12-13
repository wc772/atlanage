Set-Location $PSScriptRoot

function Invoke-Protected([string]$exe, [string]$argStr, [string]$outFile, [int]$secs = 900) {
    $p = Start-Process -FilePath $exe -ArgumentList $argStr -NoNewWindow -PassThru `
        -RedirectStandardOutput $outFile -RedirectStandardError "$outFile.err"
    $deadline = (Get-Date).AddSeconds($secs)
    while (-not $p.HasExited) {
        if ((Get-Date) -gt $deadline) { $p.Kill(); Write-Host "KILLED: timeout" -ForegroundColor Red; return $false }
        try { $p.Refresh() } catch { break }
        if ($p.WorkingSet64 -gt (24GB)) { $p.Kill(); Write-Host "KILLED: mem>24GB" -ForegroundColor Red; return $false }
        Start-Sleep -Milliseconds 500
    }
    $p.WaitForExit()
    return $true
}

Write-Host "===== 步骤1: AT-V2.exe 自编译 -> _selfbuild.asm =====" -ForegroundColor Yellow
$ok = Invoke-Protected ".\AT-V2.exe" "编译器/atlv1.at" "_selfbuild.asm"
$selfAsmSize = if (Test-Path _selfbuild.asm) { (Get-Item _selfbuild.asm).Length } else { 0 }
if (-not $ok -or $selfAsmSize -lt 1000) {
    Write-Host "atlv1 自编译失败 (asm=${selfAsmSize}B)" -ForegroundColor Red
    Get-Content _selfbuild.asm.err -TotalCount 5 -ErrorAction SilentlyContinue
    exit 1
}
Write-Host "  自编译完成: asm=${selfAsmSize}B" -ForegroundColor Green

Write-Host "===== 步骤2: AT-V2.exe -obj 自研汇编器 -> _selfbuild.obj =====" -ForegroundColor Yellow

& .\AT-V2.exe -obj _selfbuild.asm "-out=_selfbuild.obj"
if ($LASTEXITCODE -ne 0) { Write-Host "atlv1 -obj 失败" -ForegroundColor Red; exit 1 }
Write-Host "  -obj 完成: $((Get-Item _selfbuild.obj).Length) B" -ForegroundColor Green

Write-Host "===== 步骤3: AT-V2.exe -link 自研链接器 -> AT-V2_self.exe =====" -ForegroundColor Yellow
& .\AT-V2.exe -link _selfbuild.obj "-out=AT-V2_self.exe"
if ($LASTEXITCODE -ne 0) { Write-Host "atlv1 -link 失败" -ForegroundColor Red; exit 1 }
Write-Host "  AT-V2_self.exe 生成完成（全自研链第二代）" -ForegroundColor Green

Write-Host "===== 步骤4: 输出一致性比较（自举收敛） =====" -ForegroundColor Yellow
& .\AT-V2.exe 测试/回归/t1_format.at | Out-File -FilePath "_selfbuild_a.asm" -Encoding ascii
& .\AT-V2_self.exe 测试/回归/t1_format.at | Out-File -FilePath "_selfbuild_b.asm" -Encoding ascii
$fa = Get-Content -LiteralPath "_selfbuild_a.asm" -Raw
$fb = Get-Content -LiteralPath "_selfbuild_b.asm" -Raw
if ($fa -eq $fb) {
    Write-Host "  自举收敛：AT-V2.exe 与 AT-V2_self.exe 输出一致" -ForegroundColor Green
} else {
    Write-Host "  输出不一致！" -ForegroundColor Red
    exit 1
}
Write-Host "===== 完全自举验证完成 =====" -ForegroundColor Yellow
