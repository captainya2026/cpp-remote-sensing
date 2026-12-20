$ErrorActionPreference='Stop'
Set-Location -LiteralPath (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$exe=(Resolve-Path -LiteralPath 'Launcher.exe').Path
function Invoke-Launcher([string]$option) {
    (Start-Process -FilePath $exe -ArgumentList $option -WindowStyle Hidden -PassThru -Wait).ExitCode
}
if ((Invoke-Launcher '--status') -ne 3) {throw 'Close Launcher first'}
if (Get-NetTCPConnection -State Listen -LocalPort 8080,8501 -ErrorAction SilentlyContinue) {throw 'Ports in use'}
$listener=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,8501)
$listener.Start()
try {
    if ((Invoke-Launcher '--headless') -ne 6 -or !$listener.Server.IsBound) {throw 'Port guard failed'}
} finally {$listener.Stop()}
$instance=Start-Process -FilePath $exe -ArgumentList '--headless' -WindowStyle Hidden -PassThru
try {
    for ($i=0;$i -lt 60;$i++) {
        Start-Sleep -Milliseconds 500
        if($instance.HasExited){throw "Launcher failed $($instance.ExitCode)"}
        if((Invoke-Launcher '--status') -eq 0){break}
    }
    if((Invoke-Launcher '--status') -ne 0){throw 'Readiness timeout'}
    if((Invoke-RestMethod http://127.0.0.1:8080/api/health).status -ne 'ok'){throw 'Backend'}
    if((Invoke-RestMethod http://127.0.0.1:8501/_stcore/health) -ne 'ok'){throw 'Streamlit'}
    if((Invoke-Launcher '--headless') -ne 2){throw 'Duplicate start'}
    Write-Host 'Port guard, readiness, duplicate launch OK'
} finally {
    if(!$instance.HasExited){
        $result=Invoke-Launcher '--stop'
        if($result -ne 0 -or !$instance.WaitForExit(5000)){throw "Stop returned $result"}
    }
}
if(Get-NetTCPConnection -State Listen -LocalPort 8080,8501 -ErrorAction SilentlyContinue){throw 'Child still running'}
Write-Host 'Shutdown OK'
