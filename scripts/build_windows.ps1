param(
    [string]$Clang,
    [string]$BuildDir = 'build\windows-arm64'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

if (-not $Clang) {
    $installed = Get-Command clang.exe -ErrorAction SilentlyContinue
    if ($installed) {
        $Clang = $installed.Source
    } else {
        $Clang = Join-Path $env:ProgramFiles 'LLVM\bin\clang.exe'
    }
}
$clangPath = (Get-Command $Clang -ErrorAction Stop).Source
$llvmLib = Join-Path (Split-Path -Parent $clangPath) 'llvm-lib.exe'

function Invoke-Tool {
    param([string]$Program, [string[]]$Arguments)
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE." }
}

Push-Location $root
try {
    $build = (New-Item -ItemType Directory -Force -Path $BuildDir).FullName
    $resource = (Invoke-Tool $clangPath @('-print-resource-dir')).Trim()
    $builtins = Join-Path $resource 'lib\windows\clang_rt.builtins-aarch64.lib'
    if (-not (Test-Path -LiteralPath $builtins -PathType Leaf)) {
        throw "Clang's ARM64 Windows compiler runtime was not found: $builtins"
    }
    $imports = foreach ($dll in @('kernel32', 'shell32')) {
        $lib = Join-Path $build "$dll.lib"
        $def = Join-Path $root "src\platform\windows\$dll.def"
        Invoke-Tool $llvmLib @('/machine:arm64', "/def:$def", "/out:$lib")
        $lib
    }
    $sources = Get-Content -LiteralPath 'src\sources.txt' | ForEach-Object {
        $group, $path = $_ -split '\s+', 2
        [PSCustomObject]@{ Group = $group; Path = $path.Replace('/', '\') }
    }
    $common = @(
        '--target=aarch64-pc-windows-msvc', '-std=c11', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-flto', '-DNO_LIBC',
        '-Isrc\platform\windows\include', '-nostdlib', '-fuse-ld=lld',
        '-Wl,/entry:webp_start,/subsystem:console,/opt:ref',
        'src\platform\nolibc.c', 'src\platform\windows\os.c', 'src\platform\windows\start.c',
        'src\arch\aarch64\windows_chkstk.S'
    )
    foreach ($target in @('decoder', 'encoder')) {
        $files = $sources | Where-Object { $_.Group -eq 'shared' -or $_.Group -eq $target } |
            ForEach-Object { $_.Path }
        $output = Join-Path $build "$target.exe"
        $opt = if ($target -eq 'decoder') { '-O3' } else { '-Os' }
        if ($target -eq 'encoder') {
            $files += @('-DWEBP_HAVE_PARALLEL_TOKENS', 'src\platform\windows\parallel.c')
        }
        Invoke-Tool $clangPath ($common + $files + $imports + @($builtins, $opt, '-o', $output))
        Write-Output "Built $output"
    }
} finally {
    Pop-Location
}
