[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Start', 'Measure')]
    [string]$Action,

    [Parameter(Mandatory)]
    [ValidateSet('single', 'batch', 'swap')]
    [string]$Variant,

    [Parameter(Mandatory)]
    [ValidateSet('Queue', 'Network')]
    [string]$Metric,

    [ValidateSet('open-loop', 'closed-loop')]
    [string]$Mode = 'open-loop',

    [ValidateRange(1, 4096)]
    [int]$Connections = 128,

    [ValidateRange(1, 1000000)]
    [int]$Rate = 5000,

    [ValidateRange(1, 3600)]
    [int]$DurationSeconds = 10,

    [string]$BuildRoot,
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$dataRoot = Join-Path $PSScriptRoot '..\..\performance-results\worker-queue'
if (-not $BuildRoot) {
    $BuildRoot = Join-Path $dataRoot 'experiment-builds'
}
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $dataRoot 'manual-results'
}

$isQueue = $Metric -eq 'Queue'
$build = if ($isQueue) { "$Variant-queue" } else { $Variant }
$expectedServer = (Get-Item -LiteralPath (Join-Path $BuildRoot "$build\BIN\Release\Server.exe")).FullName
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
[void][IO.Directory]::CreateDirectory($OutputDirectory)
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$listener = Get-NetTCPConnection -LocalAddress 127.0.0.1 -LocalPort 44002 -State Listen -ErrorAction SilentlyContinue

if ($Action -eq 'Start') {
    if ($listener) {
        throw "Port 44002 is already owned by PID $($listener.OwningProcess). Stop that server before switching builds."
    }
    $previousReport = [Environment]::GetEnvironmentVariable('WORKER_QUEUE_METRICS_FILE', 'Process')
    if ($isQueue) {
        $queueReport = Join-Path $OutputDirectory "queue-$Variant-$stamp.csv"
        [Environment]::SetEnvironmentVariable('WORKER_QUEUE_METRICS_FILE', $queueReport, 'Process')
        Write-Host "Queue counters saved on quit: $queueReport"
    }
    try {
        & $expectedServer
        if ($LASTEXITCODE -ne 0) {
            throw "Server exited with code $LASTEXITCODE."
        }
        if ($isQueue -and -not (Test-Path -LiteralPath $queueReport -PathType Leaf)) {
            throw "Queue report was not written: $queueReport"
        }
    } finally {
        if ($isQueue) {
            [Environment]::SetEnvironmentVariable('WORKER_QUEUE_METRICS_FILE', $previousReport, 'Process')
        }
    }
    return
}

if (-not $listener) {
    throw "Start the '$build' server and wait for it to listen on 127.0.0.1:44002."
}
$server = Get-Process -Id $listener.OwningProcess
if ($server.Path -ine $expectedServer) {
    throw "Port 44002 is owned by '$($server.Path)'. Expected '$expectedServer'."
}

$client = (Get-Item -LiteralPath (Join-Path $BuildRoot 'single\BIN\Release\BenchmarkClient.exe')).FullName
$warmup = if ($isQueue) { 0 } else { 3 }
$kind = $Metric.ToLowerInvariant()
$report = Join-Path $OutputDirectory "$kind-$Variant-$Mode-$stamp.json"
$settings = @('--host', '127.0.0.1', '--port', '44002', '--mode', $Mode,
              '--connections', "$Connections", '--workers', '2', '--message-bytes', '256',
              '--warmup-seconds', "$warmup", '--duration-seconds', "$DurationSeconds",
              '--output', $report)
if ($Mode -eq 'open-loop') {
    $settings += @('--rate', "$Rate")
}
& $client @settings
if ($LASTEXITCODE -notin @(0, 2)) {
    throw "BenchmarkClient exited with code $LASTEXITCODE."
}
Write-Host "Benchmark report: $report"
if ($isQueue) {
    Write-Host 'Enter quit in the server console to save the queue CSV.'
}
