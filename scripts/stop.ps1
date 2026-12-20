$ErrorActionPreference='Stop'
$exe = Join-Path (Split-Path -Parent $PSScriptRoot) 'Launcher.exe'
if (!(Test-Path -LiteralPath $exe)) {throw '请先运行首次安装。'}
$code=(Start-Process -FilePath $exe -ArgumentList '--stop' -Wait -PassThru -WindowStyle Hidden).ExitCode
switch ($code) {
    0 {Write-Host '平台已关闭。'}
    3 {Write-Host '当前项目没有由启动器管理的服务。'}
    5 {Write-Host '关闭请求已发送，等待正在执行的任务完成。'}
    default {throw "无法关闭平台，返回码 $code"}
}
