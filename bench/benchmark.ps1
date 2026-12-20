param(
    [string]$ExePath = "$PSScriptRoot\..\build\ZephyrAI.exe",
    [int]$StartupRuns = 5
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $ExePath)) {
    throw "Executable not found at $ExePath. Run build.ps1 first."
}

$item = Get-Item $ExePath
$sizeKB = [math]::Round($item.Length / 1KB, 1)
$sizeMB = [math]::Round($item.Length / 1MB, 3)

Write-Host "=== Zephyr AI Real Performance Benchmark ===" -ForegroundColor Cyan
Write-Host "Binary: $($item.FullName)"
Write-Host "Binary Size: $sizeKB KB ($sizeMB MB)"

# 1. Measure cold startup + first paint time (runs --bench-startup)
$startupTimes = @()
for ($i = 1; $i -le $StartupRuns; $i++) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $ExePath -ArgumentList "--bench-startup" -PassThru
    $p.WaitForExit()
    $sw.Stop()
    $startupTimes += $sw.Elapsed.TotalMilliseconds
}
$avgStartup = [math]::Round(($startupTimes | Measure-Object -Average).Average, 1)
$minStartup = [math]::Round(($startupTimes | Measure-Object -Minimum).Minimum, 1)
$maxStartup = [math]::Round(($startupTimes | Measure-Object -Maximum).Maximum, 1)
Write-Host "Startup + First Paint (avg of $StartupRuns): $avgStartup ms (min: $minStartup ms, max: $maxStartup ms)"

# 2. Measure Idle RAM & CPU (5-second sample after launch)
$proc = Start-Process -FilePath $ExePath -PassThru
Start-Sleep -Milliseconds 1500
$proc.Refresh()
$cpuBefore = $proc.TotalProcessorTime.TotalMilliseconds
$wsIdleMB = [math]::Round($proc.WorkingSet64 / 1MB, 2)
$pmIdleMB = [math]::Round($proc.PrivateMemorySize64 / 1MB, 2)
$peakIdleMB = [math]::Round($proc.PeakWorkingSet64 / 1MB, 2)

Start-Sleep -Seconds 3
$proc.Refresh()
$cpuAfter = $proc.TotalProcessorTime.TotalMilliseconds
$cpuIdleMs = [math]::Round($cpuAfter - $cpuBefore, 2)
$cpuIdlePct = [math]::Round(($cpuIdleMs / 3000.0 / [Environment]::ProcessorCount) * 100.0, 3)

Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue

Write-Host "Idle Working Set RAM : $wsIdleMB MB (Peak: $peakIdleMB MB)"
Write-Host "Idle Private Commit  : $pmIdleMB MB"
Write-Host "Idle CPU (3s sample) : $cpuIdleMs ms total ($cpuIdlePct% across $([Environment]::ProcessorCount) logical cores)"
Write-Host "============================================" -ForegroundColor Cyan
