# build_aui3.ps1 - AUI V3 C runtime build/selftest
#   .\build_aui3.ps1            # build+run selftest, then AT obj and backend DLL
#   .\build_aui3.ps1 -SelftestOnly
#   .\build_aui3.ps1 -ObjOnly
# Requires gcc (MinGW-W64). The AUI obj is an add-on obj, not in the bootstrap chain.
param(
    [switch]$SelftestOnly,
    [switch]$ObjOnly,
    [switch]$WithGdiText   # A/B 对照用：编回"带 GDI 文本兜底"的旧变体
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
        # Default: GDI-free text . Products carry their own embedded font
        # Use -WithGdiText to build the old variant for A/B comparison.
        $textdef = @()
        if (-not $WithGdiText) { $textdef = @('-DA3UI_NO_GDI_TEXT') }
        Invoke-Checked 'gcc' ($freestanding + $textdef + $inc + $warn + @(
            'c-atlanage/runtime/atl_aui3.c',
            '-o', 'atl_aui3.obj'
        ))
        $obj = Get-Item 'atl_aui3.obj'
        if ($obj.Length -lt 20000) { throw "atl_aui3.obj too small: $($obj.Length) B" }
        Write-Host "OK atl_aui3.obj $($obj.Length) B"

        # self-hosted glyph rasterizer (separate translation unit).
        # links it into the AT chain via AT-V2's "-link atl_a3_font.obj".
        $fargs = $freestanding + @('-DA3F_USE_A3_HEAP') + $inc + $warn + @(
            'c-atlanage/runtime/atl_a3_font.c',
            '-o', 'atl_a3_font.obj'
        )
        Invoke-Checked 'gcc' $fargs
        $fobj = Get-Item 'atl_a3_font.obj'
        if ($fobj.Length -lt 5000) { throw "atl_a3_font.obj too small: $($fobj.Length) B" }
        Write-Host "OK atl_a3_font.obj $($fobj.Length) B"

        $bargs = @('-shared', '-O2', '-static-libgcc', '-fno-exceptions', '-fno-rtti',
            '-Ithird_party/vulkan/include',
            'c-atlanage/runtime/atl_aui3_backends.c',
            'c-atlanage/runtime/atl_a3_layout.cpp',
            'c-atlanage/runtime/atl_a3_effects.cpp',
            'c-atlanage/runtime/atl_a3_glass.cpp',
            'c-atlanage/runtime/atl_a3_composition.cpp',
            'c-atlanage/runtime/atl_a3_access.cpp',
            '-o', 'atl_aui3_backends.dll',
            '-ld3d11', '-ldxgi', '-ld2d1', '-ldwrite', '-ldcomp', '-lwindowscodecs', '-ldxguid', '-lole32', '-loleaut32', '-luuid', '-luser32')
        Invoke-Checked 'gcc' $bargs
        $b = Get-Item 'atl_aui3_backends.dll'
        if ($b.Length -lt 20000) { throw "atl_aui3_backends.dll too small: $($b.Length) B" }
        Write-Host "OK atl_aui3_backends.dll $($b.Length) B"
    }

    Write-Host 'build_aui3: DONE'
} finally {
    Pop-Location
}
