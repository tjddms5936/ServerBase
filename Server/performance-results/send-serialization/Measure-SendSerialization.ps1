[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('before', 'after')]
    [string]$Variant,

    [Parameter(Mandatory)]
    [ValidateSet('Counts', 'Cpu')]
    [string]$Metric,

    [ValidateRange(0, 1000000)]
    [int]$Rate = 0,

    [ValidateRange(0, 3600)]
    [int]$DurationSeconds = 0,

    [string]$BuildRoot = (Join-Path $env:LOCALAPPDATA 'mymy-sendperf-dfvuclmk'),
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'manual-results')
)

$ErrorActionPreference = 'Stop'
$isCpu = $Metric -eq 'Cpu'
if ($Rate -eq 0) {
    $Rate = if ($isCpu) { 5000 } else { 1000 }
}
if ($DurationSeconds -eq 0) {
    $DurationSeconds = if ($isCpu) { 30 } else { 5 }
}

$build = if ($isCpu) { $Variant } else { "$Variant-counts" }
$serverExe = (Get-Item -LiteralPath (Join-Path $BuildRoot "$build\BIN\Release\Server.exe")).FullName
$clientExe = (Get-Item -LiteralPath (Join-Path $BuildRoot 'before\BIN\Release\BenchmarkClient.exe')).FullName
$listener = Get-NetTCPConnection -LocalAddress 127.0.0.1 -LocalPort 44001 -State Listen -ErrorAction SilentlyContinue
if (-not $listener) {
    throw "Start the server for '$build' and wait for it to listen on 127.0.0.1:44001."
}
$server = Get-Process -Id $listener.OwningProcess
if ($server.Path -ine $serverExe) {
    throw "Port 44001 is owned by '$($server.Path)'. Expected '$serverExe'."
}

$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)
[void][System.IO.Directory]::CreateDirectory($OutputDirectory)
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$prefix = Join-Path $OutputDirectory "$($Metric.ToLowerInvariant())-$Variant-$stamp"
$clientJson = "$prefix.json"
$settings = @('--host', '127.0.0.1', '--port', '44001', '--mode', 'open-loop',
              '--rate', "$Rate", '--connections', '16', '--workers', '2',
              '--message-bytes', '256', '--warmup-seconds', '0')

if ($isCpu) {
    # Warm up separately so these requests are outside the CPU snapshot interval.
    & $clientExe @settings --duration-seconds 3 | Out-Null
    if ($LASTEXITCODE -notin @(0, 2)) {
        throw "Warm-up failed with exit code $LASTEXITCODE."
    }
    $server.Refresh()
    $cpuStart = $server.TotalProcessorTime
    $interval = [System.Diagnostics.Stopwatch]::StartNew()
}

& $clientExe @settings --duration-seconds "$DurationSeconds" --output $clientJson
$clientExit = $LASTEXITCODE

if ($isCpu) {
    $server.Refresh()
    $cpuEnd = $server.TotalProcessorTime
    $interval.Stop()
}
if ($clientExit -notin @(0, 2)) {
    throw "BenchmarkClient failed with exit code $clientExit."
}

$report = Get-Content -Raw -LiteralPath $clientJson | ConvertFrom-Json
$samples = $report.measurement
if ($report.connections.connected -ne 16 -or $samples.failed_requests -gt 0 -or $samples.unfinished_requests -gt 0) {
    Write-Warning 'Connection or request errors occurred. Review the JSON before using this run in a comparison.'
}
if ($samples.missed_requests -gt 0) {
    Write-Warning 'Some scheduled requests were omitted. Compare actual submission rates and both omission counters.'
}

Write-Host "Benchmark report: $clientJson"
if (-not $isCpu) {
    Write-Host 'Enter quit in the server console and record the SEND_SERIALIZATION line.'
    return
}

$valid = [long]$samples.valid_responses
if ($valid -le 0) {
    throw 'No valid responses. CPU time per valid packet is undefined.'
}
$cpuTicks = ($cpuEnd - $cpuStart).Ticks
$cpuReport = [pscustomobject][ordered]@{
    variant                 = $Variant
    server_pid              = $server.Id
    measure_seconds         = $DurationSeconds
    cpu_interval_wall_ms    = [Math]::Round($interval.Elapsed.TotalMilliseconds, 3)
    target_requests_per_sec = $Rate
    submitted_per_sec       = $samples.requests_submitted_per_sec
    valid_responses         = $valid
    failed_requests         = $samples.failed_requests
    missed_schedule         = $samples.missed_schedule
    missed_no_idle          = $samples.missed_no_idle_connection
    server_cpu_ms           = [Math]::Round($cpuTicks / 10000.0, 3)
    server_cpu_us_per_packet = [Math]::Round($cpuTicks / (10.0 * $valid), 6)
    benchmark_json          = [System.IO.Path]::GetFileName($clientJson)
}
$csv = "$prefix.csv"
$cpuReport | Export-Csv -LiteralPath $csv -NoTypeInformation -Encoding UTF8 -NoClobber
$cpuReport | Format-List
Write-Host "CPU report: $csv"
