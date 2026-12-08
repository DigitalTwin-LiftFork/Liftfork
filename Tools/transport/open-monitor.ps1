param([switch]$CheckOnly)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$savedDirectory = Join-Path $projectRoot 'Saved'
New-Item -ItemType Directory -Path $savedDirectory -Force | Out-Null
$launchLog = Join-Path $savedDirectory 'transport-monitor-launch.log'
$baseUrl = 'http://127.0.0.1:8765'

function Get-MonitorHealth {
    try {
        $health = Invoke-RestMethod -Uri "$baseUrl/api/health" -TimeoutSec 2 -ErrorAction Stop
        if ($health.service -eq 'LiftforkTransport') { return $health }
    } catch { }
    return $null
}

function Test-MonitorPort {
    $client = New-Object Net.Sockets.TcpClient
    try {
        $task = $client.ConnectAsync('127.0.0.1', 8765)
        if ($task.Wait(500)) { return $client.Connected }
    } catch { }
    finally { $client.Dispose() }
    return $false
}

function Find-MonitorPython {
    $candidates = @()
    foreach ($name in @('python.exe','python3.exe')) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if ($command -and $command.Source -notlike '*\Microsoft\WindowsApps\python*.exe') { $candidates += $command.Source }
    }
    # Installed Python first; the Codex bundled interpreter is an offline fallback.
    foreach ($registryRoot in @('HKCU:\Software\Python\PythonCore','HKLM:\Software\Python\PythonCore')) {
        foreach ($versionKey in @(Get-ChildItem $registryRoot -ErrorAction SilentlyContinue)) {
            $installKey = Get-Item (Join-Path $versionKey.PSPath 'InstallPath') -ErrorAction SilentlyContinue
            if ($installKey) {
                $executable = $installKey.GetValue('ExecutablePath')
                if ($executable) { $candidates += $executable }
            }
        }
    }
    $runtimeRoots = @()
    if (Get-Command Get-AppxPackage -ErrorAction SilentlyContinue) {
        $runtimeRoots += @(Get-AppxPackage -Name '*CodexPrimaryRuntime*' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty InstallLocation)
    }
    $runtimeRoots += @(Get-ChildItem (Join-Path $env:ProgramFiles 'WindowsApps') -Filter 'OpenAI.CodexPrimaryRuntime*' -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -ExpandProperty FullName)
    foreach ($runtimeRoot in $runtimeRoots) { if ($runtimeRoot) { $candidates += Join-Path $runtimeRoot 'dependencies\python\python.exe' } }
    foreach ($candidate in @($candidates | Select-Object -Unique)) {
        if (!(Test-Path -LiteralPath $candidate -PathType Leaf)) { continue }
        try {
            $version = & $candidate -c "import sys; print('monitor-python-ok' if sys.version_info >= (3,10) else 'unsupported')" 2>$null
            if ($LASTEXITCODE -eq 0 -and $version -eq 'monitor-python-ok') { return $candidate }
        } catch { continue }
    }
    throw 'Python 3.10 이상을 찾지 못했습니다. Python 설치 후 다시 실행해 주세요.'
}

try {
    $health = Get-MonitorHealth
    if (!$health) {
        if (Test-MonitorPort) { throw '8765 포트가 사용 중입니다. 이전 운반 서버를 종료한 뒤 다시 실행해 주세요.' }
        $pythonPath = Find-MonitorPython
        $serverPath = Join-Path $PSScriptRoot 'server.py'
        $server = Start-Process -FilePath $pythonPath -ArgumentList @('"' + $serverPath + '"') -WorkingDirectory $projectRoot -WindowStyle Hidden -RedirectStandardOutput (Join-Path $savedDirectory 'transport-server.log') -RedirectStandardError (Join-Path $savedDirectory 'transport-server-error.log') -PassThru
        $deadline = (Get-Date).AddSeconds(20)
        do {
            Start-Sleep -Milliseconds 200
            $health = Get-MonitorHealth
            if ($health) { break }
            if ($server.HasExited) { throw '서버가 시작되지 않았습니다. Saved\transport-server-error.log를 확인해 주세요.' }
        } while ((Get-Date) -lt $deadline)
        if (!$health) { throw '서버 시작 시간이 초과됐습니다. Saved\transport-server-error.log를 확인해 주세요.' }
    }
    if ([IO.Path]::GetFullPath($health.project_root).TrimEnd('\') -ine $projectRoot.TrimEnd('\')) {
        throw '다른 프로젝트 폴더의 운반 서버가 실행 중입니다. 그 서버를 종료하고 다시 실행해 주세요.'
    }
    if ($CheckOnly) { Write-Output "MONITOR_READY $projectRoot"; exit 0 }
    $browsers = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft\Edge\Application\msedge.exe'),
        (Join-Path $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'),
        (Join-Path $env:LOCALAPPDATA 'Google\Chrome\Application\chrome.exe'),
        (Join-Path $env:LOCALAPPDATA 'Microsoft\Edge\Application\msedge.exe')
    )
    $browser = $browsers | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    if ($browser) {
        Start-Process -FilePath $browser -ArgumentList @("--app=$baseUrl/",'--new-window','--window-size=1180,900') -WindowStyle Normal
        Write-Output 'MONITOR_OPENED separate window'
    } else {
        Start-Process $baseUrl
        Write-Output 'MONITOR_OPENED default browser'
    }
} catch {
    $message = $_.Exception.Message
    Add-Content -LiteralPath $launchLog -Value ((Get-Date -Format s) + ' ' + $message) -Encoding UTF8
    try {
        if ($CheckOnly) { Write-Output ("MONITOR_ERROR " + $message); exit 1 }
        Add-Type -AssemblyName System.Windows.Forms
        [Windows.Forms.MessageBox]::Show($message, 'Liftfork 운반 모니터') | Out-Null
    } catch { Write-Error $message }
    exit 1
}
