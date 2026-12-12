param(
    [string]$BuildDir = "build",
    [string]$Config = "Release",
    [int]$Frames = 60,
    [int]$Width = 1280,
    [int]$Height = 720,
    [string]$OutDir = "build/bench-results"
)

# M10 benchmark matrix: dense/flat A/B/C plus flat B with SSAA 2x/4x.
# Raw stdout is kept per scenario; summary.md is a convenience table.
$ErrorActionPreference = "Stop"
# The app writes UTF-8; PowerShell 5.1 otherwise decodes native stdout with the
# active ANSI code page and stores mojibake in the raw logs.
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

if ($Frames -le 0) { throw "Frames must be > 0" }
if ($Width -le 0 -or $Height -le 0) { throw "Width/Height must be > 0" }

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

$resultDir = Resolve-UnderRepo $OutDir
New-Item -ItemType Directory -Force -Path $resultDir | Out-Null

Write-Host "== M10 bench =="
Write-Host "repo:   $repoRoot"
Write-Host "exe:    $exe"
Write-Host "config: $Config  frames: $Frames  size: ${Width}x${Height}"
Write-Host "out:    $resultDir"

& cmake --build $buildPath --config $Config
if ($LASTEXITCODE -ne 0) { throw "cmake --build failed with exit code $LASTEXITCODE" }

$scenarios = @(
    @{ Name = "dense-a";      Args = @("--dense", "100000", "--backend", "a", "--threads", "0") },
    @{ Name = "dense-b";      Args = @("--dense", "100000", "--backend", "b", "--threads", "0") },
    @{ Name = "dense-c";      Args = @("--dense", "100000", "--backend", "c", "--threads", "0") },
    @{ Name = "flat-a";       Args = @("--flat", "50000", "--backend", "a", "--threads", "0") },
    @{ Name = "flat-b";       Args = @("--flat", "50000", "--backend", "b", "--threads", "0") },
    @{ Name = "flat-c";       Args = @("--flat", "50000", "--backend", "c", "--threads", "0") },
    @{ Name = "flat-b-ssaa2"; Args = @("--flat", "50000", "--backend", "b", "--threads", "0", "--ssaa", "2") },
    @{ Name = "flat-b-ssaa4"; Args = @("--flat", "50000", "--backend", "b", "--threads", "0", "--ssaa", "4") }
)

function Get-Number([string]$Text, [string]$Pattern) {
    if ($Text -and ($Text -match $Pattern)) { return [double]$Matches[1] }
    return $null
}

function Format-Number($Value, [string]$Format) {
    if ($null -eq $Value) { return "n/a" }
    return [string]::Format([Globalization.CultureInfo]::InvariantCulture, $Format, [double]$Value)
}

$rows = @()
foreach ($scenario in $scenarios) {
    $name = $scenario.Name
    $logPath = Join-Path $resultDir ($name + ".txt")
    $bmpPath = Join-Path $resultDir ($name + ".bmp")
    $cmdArgs = @("--bench", [string]$Frames, "--width", [string]$Width, "--height", [string]$Height) +
               $scenario.Args + @("--out", $bmpPath)

    Write-Host ""
    Write-Host ("== {0} ==" -f $name)
    Write-Host ("soft-raster.exe " + ($cmdArgs -join " "))

    $raw = & $exe @cmdArgs 2>&1
    $exitCode = $LASTEXITCODE
    $lines = @($raw | ForEach-Object { $_.ToString() })
    $lines | Set-Content -Encoding UTF8 -Path $logPath
    $lines | ForEach-Object { Write-Host $_ }

    if ($exitCode -ne 0) {
        throw "benchmark $name failed with exit code $exitCode"
    }
    if (-not (Test-Path $bmpPath)) {
        throw "benchmark $name did not write $bmpPath"
    }

    $offLines = @($lines | Where-Object { $_ -match '^\[offscreen\] \d+x\d+, ' })
    $offLine = $null
    if ($offLines.Count -gt 0) { $offLine = $offLines[$offLines.Count - 1] }

    $benchLines = @($lines | Where-Object { $_ -match '^\[bench\]' })
    $benchLine = $null
    if ($benchLines.Count -gt 0) { $benchLine = $benchLines[$benchLines.Count - 1] }

    $ms = Get-Number $offLine '([0-9]+\.[0-9]+) ms/'
    $fps = $null
    if ($null -ne $ms -and $ms -gt 0.0) { $fps = 1000.0 / $ms }

    $raster = Get-Number $benchLine ' raster ([0-9]+\.[0-9]+)'
    $rasterCpu = Get-Number $benchLine ' rasterCpu ([0-9]+\.[0-9]+)'
    $total = Get-Number $benchLine ' total ([0-9]+\.[0-9]+)'
    $resolve = Get-Number $benchLine ' resolve ([0-9]+\.[0-9]+)'
    $buildLines = @($lines | Where-Object { $_ -match '^\[offscreen\] soft-raster ' })
    $buildInfo = $null
    if ($buildLines.Count -gt 0) { $buildInfo = $buildLines[0] }

    $rows += [pscustomobject]@{
        Scenario   = $name
        MsPerFrame = $ms
        Fps        = $fps
        Raster     = $raster
        RasterCpu  = $rasterCpu
        Total      = $total
        Resolve    = $resolve
        BuildInfo  = $buildInfo
    }
}

$summaryPath = Join-Path $resultDir "summary.md"
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# soft-raster bench summary")
$md.Add("")
$md.Add(("- date: {0}" -f (Get-Date).ToString("yyyy-MM-dd HH:mm:ss")))
$md.Add(("- exe: {0}" -f $exe))
$md.Add(("- frames: {0}, size: {1}x{2}" -f $Frames, $Width, $Height))
if ($rows.Count -gt 0) { $md.Add(("- build: {0}" -f $rows[0].BuildInfo)) }
$md.Add("")
$md.Add("| scenario | ms/frame | fps | raster | rasterCpu | total | resolve |")
$md.Add("|---|---:|---:|---:|---:|---:|---:|")
foreach ($row in $rows) {
    $line = "| {0} | {1} | {2} | {3} | {4} | {5} | {6} |" -f `
        $row.Scenario,
        (Format-Number $row.MsPerFrame "{0:F3}"),
        (Format-Number $row.Fps "{0:F2}"),
        (Format-Number $row.Raster "{0:F3}"),
        (Format-Number $row.RasterCpu "{0:F3}"),
        (Format-Number $row.Total "{0:F3}"),
        (Format-Number $row.Resolve "{0:F3}")
    $md.Add($line)
}
$md.Add("")
$md.Add('`[offscreen]` ms/frame includes clear/HUD/sink and resolve; `[bench]` total is drawRange only; `resolve` is measured separately.')
$md | Set-Content -Encoding UTF8 -Path $summaryPath

Write-Host ""
Write-Host "summary: $summaryPath"
Write-Host ("raw logs: {0} scenario(s) in {1}" -f $rows.Count, $resultDir)
