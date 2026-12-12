param(
    [string]$BuildDir = "build",
    [string]$Config = "Debug",
    [switch]$SkipTests,
    [switch]$Write
)

# M10 golden check/regenerate driver.
# Default is CHECK ONLY: render into build/golden-regen and compare with assets.
# -Write overwrites assets/golden and assets/tga/checker.tga; only use it with
# explicit product-owner approval (the repository's regression discipline).
$ErrorActionPreference = "Stop"
# The app writes UTF-8; decode native stdout as UTF-8 in Windows PowerShell 5.1.
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Set-Location $repoRoot

function Resolve-UnderRepo([string]$Path) {
    if ([System.IO.Path]::IsPathRooted($Path)) { return $Path }
    return (Join-Path $repoRoot $Path)
}

$buildPath = Resolve-UnderRepo $BuildDir
$exe = Join-Path (Join-Path $buildPath $Config) "soft-raster.exe"
if (-not (Test-Path $exe)) {
    $exe = Join-Path $buildPath "soft-raster.exe"
}
if (-not (Test-Path $exe)) {
    throw "soft-raster.exe not found under $buildPath (Config=$Config). Build first."
}

Write-Host "== M10 golden driver =="
Write-Host "repo:  $repoRoot"
Write-Host "exe:   $exe"
Write-Host "mode:  $(if ($Write) { 'WRITE (overwrites assets)' } else { 'CHECK (assets untouched)' })"

& cmake --build $buildPath --config $Config
if ($LASTEXITCODE -ne 0) { throw "cmake --build failed with exit code $LASTEXITCODE" }

if ($Write) {
    Write-Warning "WRITE mode overwrites assets/golden/*.bmp and assets/tga/checker.tga."
    Write-Warning "Only do this after the product owner has visually approved the new images."
    $outDir = $repoRoot
} else {
    $outDir = Join-Path $buildPath "golden-regen"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
}

$jobs = @(
    @{ Name = "m3_cube.bmp";          Args = @($exe, "--golden-write",          (Join-Path $outDir "assets/golden/m3_cube.bmp")) },
    @{ Name = "m4_textured_cube.bmp"; Args = @($exe, "--golden-write-textured", (Join-Path $outDir "assets/golden/m4_textured_cube.bmp")) },
    @{ Name = "m6_lit_sphere.bmp";    Args = @($exe, "--golden-write-lit",      (Join-Path $outDir "assets/golden/m6_lit_sphere.bmp")) },
    @{ Name = "checker.tga";          Args = @($exe, "--emit-checker-tga",      (Join-Path $outDir "assets/tga/checker.tga")) }
)

foreach ($job in $jobs) {
    $outputPath = $job.Args[$job.Args.Count - 1]
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputPath) | Out-Null
    & $job.Args[0] $job.Args[1] $outputPath
    if ($LASTEXITCODE -ne 0) {
        throw "golden generation failed for $($job.Name) with exit code $LASTEXITCODE"
    }
    if (-not (Test-Path $outputPath)) {
        throw "golden generation reported success but did not write $outputPath"
    }
}

function Show-BytesDiff([string]$leftPath, [string]$rightPath) {
    if (-not (Test-Path $leftPath)) {
        Write-Host ("  assets:  MISSING {0}" -f $leftPath)
        return
    }
    $left = [System.IO.File]::ReadAllBytes($leftPath)
    $right = [System.IO.File]::ReadAllBytes($rightPath)
    if ($left.Length -ne $right.Length) {
        Write-Host ("  bytes:   LENGTH {0} vs {1}" -f $left.Length, $right.Length)
        return
    }
    $diffs = 0
    $first = -1
    for ($i = 0; $i -lt $left.Length; ++$i) {
        if ($left[$i] -ne $right[$i]) {
            if ($first -lt 0) { $first = $i }
            $diffs++
        }
    }
    if ($diffs -eq 0) {
        Write-Host "  bytes:   identical"
    } else {
        Write-Host ("  bytes:   differs: {0} byte(s), first at offset {1}" -f $diffs, $first)
    }
}

Write-Host ""
Write-Host "generated files:"
foreach ($job in $jobs) {
    $outputPath = $job.Args[$job.Args.Count - 1]
    $hash = (Get-FileHash -Algorithm SHA256 $outputPath).Hash
    Write-Host ("  {0,-24} {1}  {2}" -f $job.Name, $hash, $outputPath)
}

if (-not $Write) {
    Write-Host ""
    Write-Host "comparison against committed assets (check mode never writes assets):"
    $checks = @(
        @{ Name = "m3_cube.bmp";          Asset = (Join-Path $repoRoot "assets/golden/m3_cube.bmp");          Generated = (Join-Path $outDir "assets/golden/m3_cube.bmp") },
        @{ Name = "m4_textured_cube.bmp"; Asset = (Join-Path $repoRoot "assets/golden/m4_textured_cube.bmp"); Generated = (Join-Path $outDir "assets/golden/m4_textured_cube.bmp") },
        @{ Name = "m6_lit_sphere.bmp";    Asset = (Join-Path $repoRoot "assets/golden/m6_lit_sphere.bmp");    Generated = (Join-Path $outDir "assets/golden/m6_lit_sphere.bmp") },
        @{ Name = "checker.tga";          Asset = (Join-Path $repoRoot "assets/tga/checker.tga");              Generated = (Join-Path $outDir "assets/tga/checker.tga") }
    )
    foreach ($check in $checks) {
        Write-Host ("{0}:" -f $check.Name)
        Show-BytesDiff $check.Asset $check.Generated
    }
    Write-Host ""
    Write-Host "Note: m3_cube.bmp is known to differ by 2 bytes (each +/-1) since it was"
    Write-Host "generated at an older commit; ctest's +/-1 gate is the authority for it."
}

if (-not $SkipTests) {
    Write-Host ""
    Write-Host "running ctest..."
    & ctest --test-dir $buildPath -C $Config --timeout 60 --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        throw "ctest failed with exit code $LASTEXITCODE"
    }
}

Write-Host ""
Write-Host "OK"
