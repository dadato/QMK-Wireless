param(
    [string]$Keil = 'D:\Keil_v5\UV4\UV4.exe'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$project = Join-Path $root 'keil\fr2012a\boot_module\boot_module.uvprojx'
$out = Join-Path $root 'build\keil\fr2012a\boot_module'
if (!(Test-Path -LiteralPath $Keil -PathType Leaf)) {
    throw "Keil UV4 not found: $Keil"
}
New-Item -ItemType Directory -Path $out -Force | Out-Null
$log = Join-Path $out 'build.log'
$started = Get-Date
$process = Start-Process -FilePath $Keil -ArgumentList @('-r', ('"' + $project + '"'), '-t', 'boot_module', '-o', ('"' + $log + '"')) -WorkingDirectory $root -Wait -PassThru
if (Test-Path -LiteralPath $log) {
    Get-Content -LiteralPath $log | Write-Output
}
if ($process.ExitCode -notin @(0, 1)) {
    throw "Keil build failed (exit $($process.ExitCode)): $log"
}
foreach ($extension in @('axf', 'hex', 'bin')) {
    $artifact = Get-Item -LiteralPath (Join-Path $out "bridge_boot_module.$extension")
    if ($artifact.Length -eq 0 -or $artifact.LastWriteTime -lt $started) {
        throw "Keil did not generate a fresh artifact: $($artifact.FullName)"
    }
    Write-Output "$($artifact.FullName) ($($artifact.Length) bytes)"
}
