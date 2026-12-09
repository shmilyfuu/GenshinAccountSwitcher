param([Parameter(Mandatory=$true)][string]$PackageRoot)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path $PackageRoot).Path
$app = Join-Path $root 'app'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual C++ toolchain not found' }
$toolVersion = (Get-Content (Join-Path $vs 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
$dumpbin = Join-Path $vs "VC\Tools\MSVC\$toolVersion\bin\Hostx64\x64\dumpbin.exe"
if (!(Test-Path $dumpbin)) { throw "dumpbin not found: $dumpbin" }
$redistRoot = Join-Path $vs 'VC\Redist\MSVC'
$redist = Get-ChildItem $redistRoot -Directory | Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } | Sort-Object { [version]$_.Name } -Descending | ForEach-Object {
    $x64 = Join-Path $_.FullName 'x64'
    if (Test-Path $x64) { Get-ChildItem $x64 -Directory -Filter 'Microsoft.VC*.CRT' }
} | Select-Object -First 1
$pattern = '^\s*((?:vcruntime|msvcp|msvcr|concrt|vccorlib|vcomp|mfc|mfcm|atl)[0-9][a-z0-9_]*\.dll)\s*$'
$checked = @{}
$queue = [System.Collections.Generic.Queue[string]]::new()
Get-ChildItem $root -File -Recurse | Where-Object { $_.Extension -in '.exe','.dll' } | ForEach-Object { $queue.Enqueue($_.FullName) }
while ($queue.Count) {
    $binary = $queue.Dequeue()
    if ($checked.ContainsKey($binary)) { continue }
    $checked[$binary] = $true
    $lines = & $dumpbin /nologo /dependents $binary 2>&1
    if ($LASTEXITCODE -ne 0) { throw "Dependency inspection failed: $binary" }
    foreach ($line in $lines) {
        if ([string]$line -notmatch $pattern) { continue }
        $dll = $Matches[1].ToLowerInvariant()
        if ($binary -eq (Join-Path $root 'GameLauncher.exe')) {
            throw "Bootstrap must not depend on external CRT: $dll"
        }
        $binaryDirectory = Split-Path $binary -Parent
        $workerRoot = Join-Path $app 'fps-worker'
        $destination = if ($binaryDirectory -eq $workerRoot) { Join-Path $workerRoot $dll } else { Join-Path $app $dll }
        if (!(Test-Path $destination)) {
            if (!$redist) { throw "VC++ redistributable directory not found: $dll" }
            $source = Join-Path $redist.FullName $dll
            if (!(Test-Path $source)) { throw "Missing redistributable dependency $dll required by $binary" }
            Copy-Item $source $destination
            $queue.Enqueue($destination)
            Write-Host "Bundled CRT: $dll"
        }
        Write-Host "$(Split-Path $binary -Leaf) -> $dll"
    }
}
Write-Host "Inspected $($checked.Count) PE files for VC++ runtime dependencies."
