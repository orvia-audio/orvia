# Windows engine startup and resource use with a deliberately unavailable route.
# The first pair warms the executable and driver caches. No recording is made.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Reference,
    [Parameter(Mandatory)][string]$Candidate,
    [ValidateRange(1,100)][int]$Rounds = 10,
    [ValidateRange(1,120)][int]$Seconds = 10
)
$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'Run with PowerShell 7.4+ on Windows' }

function Measure-OrviaEngine([string]$Path, [int]$Round, [int]$Duration) {
    $image = Get-Item -LiteralPath $Path
    $profileRoot = [System.IO.Directory]::CreateTempSubdirectory('orvia-engine-')
    $dir = $profileRoot.CreateSubdirectory('Orvia').FullName
    $status = Join-Path $dir 'status.json'
    $observe = Join-Path $dir 'observe'
    $settings = @{
        # Use well-formed absent endpoint IDs so the OS can resolve their state.
        input = 'wasapi:{0.0.1.00000000}.{00000000-0000-0000-0000-000000000098}'
        output = 'wasapi:{0.0.0.00000000}.{00000000-0000-0000-0000-000000000099}'
        check_updates_automatically = $false
    } | ConvertTo-Json -Compress
    [IO.File]::WriteAllText((Join-Path $dir 'settings.json'),$settings)
    $start = [Diagnostics.ProcessStartInfo]::new($image.FullName)
    $start.Environment['LOCALAPPDATA'] = $profileRoot.FullName
    $start.UseShellExecute = $false
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    $start.CreateNoWindow = $true
    $engine = $null
    try {
        [IO.File]::WriteAllText($observe,'1')
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $engine = [Diagnostics.Process]::Start($start)
        # Windows may publish the file name before the writer closes its handle.
        $text = $null
        while (!$text) {
            if ($watch.Elapsed.TotalSeconds -gt 15 -or $engine.HasExited) { throw "No report from $Path" }
            if ([IO.File]::Exists($status)) {
                try {
                    $text = [IO.File]::ReadAllText($status)
                    if ($text) { break }
                } catch [IO.IOException] {
                    # Retry a sharing violation within the same deadline.
                }
            }
            [Threading.Thread]::Sleep(1)
        }
        $ready = $watch.Elapsed.TotalMilliseconds
        $report = $text | ConvertFrom-Json
        if ($report.message -notlike '*disconnected*') { throw "Unexpected route on $Path" }
        $engine.Refresh()
        $initialCpu = $engine.TotalProcessorTime
        $firstPrivate = $engine.PrivateMemorySize64
        $halfPrivate = $firstPrivate
        # The tray can still be initializing after the first report.
        $watch.Restart()
        [Threading.Thread]::Sleep(2000)
        $engine.Refresh()
        $cpu = $engine.TotalProcessorTime
        $settling = $watch.Elapsed.TotalMilliseconds
        $watch.Restart()
        for ($i = 0; $i -lt $Duration; $i++) {
            [IO.File]::SetLastWriteTimeUtc($observe,[datetime]::UtcNow)
            [Threading.Thread]::Sleep(1000)
            if ($i+1 -eq [Math]::Floor($Duration / 2)) {
                $engine.Refresh()
                $halfPrivate = $engine.PrivateMemorySize64
            }
        }
        $engine.Refresh()
        $spent = ($engine.TotalProcessorTime - $cpu).TotalMilliseconds
        $interval = $watch.Elapsed.TotalMilliseconds
        if ($engine.HasExited -or (Get-Content -Raw -LiteralPath $status | ConvertFrom-Json).message -ne $report.message) {
            throw "Engine changed state on $Path"
        }
        [pscustomobject]@{
            Round = $Round
            Bytes = $image.Length
            ReadyMs = [Math]::Round($ready,3)
            WorkingSet = $engine.WorkingSet64
            PeakWorkingSet = $engine.PeakWorkingSet64
            InitialPrivate = $firstPrivate
            MidPrivate = $halfPrivate
            PrivateBytes = $engine.PrivateMemorySize64
            Threads = $engine.Threads.Count
            SettlingCpuMs = ($cpu - $initialCpu).TotalMilliseconds
            SettlingMs = [Math]::Round($settling,3)
            CpuMs = $spent
            IntervalMs = [Math]::Round($interval,3)
            Message = $report.message
        }
    } finally {
        if ($engine) {
            if (!$engine.HasExited) {
                [IO.File]::WriteAllText((Join-Path $dir "stop-engine-$($engine.Id)"),'1')
                if (!$engine.WaitForExit(8000)) { throw "Timed out waiting for $($engine.Id) to stop" }
            }
            $exitCode = $engine.ExitCode
            $engine.Dispose()
            if ($exitCode) { throw "Engine exited with $exitCode" }
        }
        $current = (Resolve-Path -LiteralPath $profileRoot.FullName).ProviderPath
        $temp = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).ProviderPath.TrimEnd('\')
        if ($current -ne $profileRoot.FullName -or (Split-Path $current) -ne $temp) {
            throw "Unexpected test directory $current"
        }
        Remove-Item -LiteralPath $current -Recurse -Force
    }
}

for ($round = 0; $round -le $Rounds; $round++) {
    $order = if ($round % 2) { 'Reference','Candidate' } else { 'Candidate','Reference' }
    foreach ($name in $order) {
        $path = if ($name -eq 'Reference') { $Reference } else { $Candidate }
        $duration = if ($round) { $Seconds } else { 1 }
        $row = Measure-OrviaEngine $path $round $duration
        if ($round) { $row | Select-Object @{n='Build';e={$name}}, * }
    }
}
