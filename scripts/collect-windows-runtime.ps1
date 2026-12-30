# Completes the staged Windows runtime by following every PE import
# recursively. windeployqt does not deploy Qt5OpenGL.dll (imported by
# Qt5MultimediaWidgets.dll) and never copies the MSVC runtime, so the zip used
# to depend on DLLs already present on the build machine. This script copies
# each missing non-system dependency from Qt, vcpkg, OpenSSL, or the MSVC
# redistributable directory and fails if any dependency cannot be resolved.
param(
    [Parameter(Mandatory = $true)][string]$StagingDir,
    [Parameter(Mandatory = $true)][string]$QtBin,
    [Parameter(Mandatory = $true)][string]$VcpkgBin,
    [string[]]$ExtraDirs = @()
)

$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vs = & $vswhere -latest -products '*' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
if (-not $vs) {
    throw "No Visual Studio installation with x64 C++ tools was found."
}

$dumpbin = Get-ChildItem "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe" `
    -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
if ($null -eq $dumpbin) {
    throw "dumpbin.exe was not found under $vs\VC\Tools\MSVC"
}

$redistDirs = @(Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" `
    -Directory -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | ForEach-Object { $_.FullName })
$searchDirs = @($StagingDir, $QtBin, $VcpkgBin) + $ExtraDirs + $redistDirs |
    Where-Object { $_ -and (Test-Path $_) } |
    Select-Object -Unique

function Get-ImportNames([string]$path) {
    $lines = & $dumpbin.FullName /nologo /dependents $path
    if ($LASTEXITCODE -ne 0) {
        throw "dumpbin failed for $path"
    }
    $result = @()
    foreach ($line in $lines) {
        if ($line -match '^\s+([A-Za-z0-9_.\-]+\.dll)\s*$') {
            $result += $Matches[1]
        }
    }
    return $result
}

$seen = @{}
$pending = New-Object System.Collections.Generic.Queue[string]
foreach ($file in Get-ChildItem $StagingDir -Recurse -File -Include *.exe, *.dll) {
    $key = $file.Name.ToLowerInvariant()
    if (-not $seen.ContainsKey($key)) {
        $seen[$key] = $file.FullName
        $pending.Enqueue($file.FullName)
    }
}

while ($pending.Count -gt 0) {
    $file = $pending.Dequeue()
    foreach ($dep in Get-ImportNames $file) {
        $key = $dep.ToLowerInvariant()
        if ($seen.ContainsKey($key)) {
            continue
        }
        if ($key -match '^(api-ms-win-|ext-ms-win-)') {
            $seen[$key] = 'Windows API set'
            continue
        }
        $found = $null
        foreach ($dir in $searchDirs) {
            $candidate = Join-Path $dir $dep
            if (Test-Path -LiteralPath $candidate -PathType Leaf) {
                $found = $candidate
                break
            }
        }
        if ($null -ne $found) {
            $destination = Join-Path $StagingDir $dep
            if (-not (Test-Path -LiteralPath $destination)) {
                Copy-Item -LiteralPath $found -Destination $destination
            }
            $seen[$key] = $destination
            $pending.Enqueue($destination)
            continue
        }
        if (Test-Path -LiteralPath (Join-Path $env:WINDIR "System32\$dep")) {
            $seen[$key] = 'Windows system'
            continue
        }
        throw "Missing runtime dependency $dep (required by $file). Searched: $($searchDirs -join ', ')"
    }
}

Write-Output "Runtime dependency closure complete ($($seen.Count) DLLs considered)."
