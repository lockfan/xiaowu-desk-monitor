param(
    [int]$Keep = 5,
    [switch]$WhatIf
)

$ErrorActionPreference = 'Stop'
if ($Keep -lt 1) { throw 'Keep must be at least 1.' }

$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildRoot = Join-Path $projectRoot 'build'
if (-not (Test-Path -LiteralPath $buildRoot)) {
    Write-Output 'No build directory.'
    exit 0
}

$versioned = Get-ChildItem -LiteralPath $buildRoot -Directory |
    ForEach-Object {
        if ($_.Name -match '(?i)(?:^|[-_])(?<ver>0\.\d+\.\d+)(?:[-_]|$)') {
            [pscustomobject]@{ Directory = $_; Version = [version]$Matches.ver }
        }
    } |
    Sort-Object Version, @{ Expression = { $_.Directory.LastWriteTime }; Descending = $true } -Descending

$keepVersions = @($versioned | Select-Object -ExpandProperty Version -Unique | Select-Object -First $Keep)
$keepDirs = @($versioned | Where-Object { $_.Version -in $keepVersions } | ForEach-Object Directory)
$remove = @($versioned | Where-Object { $_.Version -notin $keepVersions } | ForEach-Object Directory)

Write-Output "Keep ($($keepDirs.Count)):`n$($keepDirs.Name -join "`n")"
Write-Output "Remove ($($remove.Count)):`n$($remove.Name -join "`n")"

if ($WhatIf) { exit 0 }
foreach ($dir in $remove) {
    if (Test-Path -LiteralPath $dir.FullName) {
        $resolved = (Resolve-Path -LiteralPath $dir.FullName).Path
        if (-not $resolved.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw "Unsafe build path: $resolved" }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
Write-Output "Removed $($remove.Count) versioned build directories."
