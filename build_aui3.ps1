# ============================================================================
# build_aui3.ps1 - AUI V3 C runtime build/selftest
#   .\build_aui3.ps1            # build+run selftest, then AT obj and backend DLL
#   .\build_aui3.ps1 -SelftestOnly
#   .\build_aui3.ps1 -ObjOnly
# Requires gcc (MinGW-W64). The AUI obj is an add-on obj, not in the bootstrap chain.
# ============================================================================
param(
    [switch]$SelftestOnly,
    [switch]$ObjOnly
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Push-Location $root
try {
    $inc = @('-Ic-atlanage/runtime', '-Ithird_party')
    $warn = @('-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-function')
    # stbi__gif_load has a 35KB stack frame; keep stack-clash probing enabled.

    $freestanding = @('-c','-O2','-ffreestanding','-fno-stack-protector','-fno-asynchronous-unwind-tables','-fno-unwind-tables','-fno-ident','-fno-common','-mno-stack-arg-probe','-fstack-clash-protection','-std=c11')

    function Invoke-Checked([string]$exe, [string[]]$argv) {
        Write-Host ">> $exe $($argv -join ' ')"
        & $exe @argv
        if ($LASTEXITCODE -ne 0) {
            throw "command failed (exit $LASTEXITCODE): $exe $($argv -join ' ')"
        }
    }

    if (-not $ObjOnly) {
        Invoke-Checked 'gcc' (@('-O2', '-std=c11', '-DAUI3_SELFTEST') + $inc + $warn + @(
            'c-atlanage/runtime/atl_aui3.c',
            'c-atlanage/runtime/atl_aui3_selftest.c',
            '-o', 'atl_aui3_selftest.exe',
            '-lgdi32', '-luser32', '-lkernel32'
        ))
        & .\atl_aui3_selftest.exe
        if ($LASTEXITCODE -ne 0) { throw "selftest failed (exit $LASTEXITCODE)" }
    }

    if (-not $SelftestOnly) {
        Invoke-Checked 'gcc' ($freestanding + $inc + $warn + @(
            'c-atlanage/runtime/atl_aui3.c',
            '-o', 'atl_aui3.obj'
        ))
        $obj = Get-Item 'atl_aui3.obj'
        if ($obj.Length -lt 20000) { throw "atl_aui3.obj too small: $($obj.Length) B" }
        Write-Host "OK atl_aui3.obj $($obj.Length) B"

        # v1.1 backend DLL: D3D11/D2D use MinGW import libs; Vulkan is loaded at runtime.
        $bargs = @('-shared', '-O2', '-std=c11',
            '-Ithird_party/vulkan/include',
            'c-atlanage/runtime/atl_aui3_backends.c',
            '-o', 'atl_aui3_backends.dll',
            '-ld3d11', '-ldxgi', '-ld2d1', '-ldxguid', '-lole32', '-lgdi32', '-luser32')
        Invoke-Checked 'gcc' $bargs
        $b = Get-Item 'atl_aui3_backends.dll'
        if ($b.Length -lt 20000) { throw "atl_aui3_backends.dll too small: $($b.Length) B" }
        Write-Host "OK atl_aui3_backends.dll $($b.Length) B"
    }

    Write-Host 'build_aui3: DONE'
} finally {
    Pop-Location
}
