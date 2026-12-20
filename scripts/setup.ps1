param([switch]$CheckOnly,[switch]$BuildOnly,[switch]$NoInstall)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:PYTHONUTF8 = '1'
$env:PIP_DISABLE_PIP_VERSION_CHECK = '1'
$env:GIT_TERMINAL_PROMPT = '0'
$python = Join-Path $root 'build\gis-env\Scripts\python.exe'
$launcher = Join-Path $root 'Launcher.exe'
$cache = Join-Path $root 'build\CMakeCache.txt'
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
function Get-DeploymentDigest([string]$FilePath) {
    $algorithm = [System.Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead((Resolve-Path -LiteralPath $FilePath).Path)
    try {return [BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-','')}
    finally {$stream.Dispose();$algorithm.Dispose()}
}
function Invoke-Checked {
    param([string]$Exe,[string[]]$Params)
    & $Exe @Params
    if ($LASTEXITCODE -ne 0) { throw "$Exe 运行失败，退出码 $LASTEXITCODE" }
}
function Install-RequiredTool {
    param([string]$Id,[string[]]$Extra=@())
    if ($CheckOnly -or $NoInstall -or $BuildOnly -or !(Get-Command winget -ErrorAction SilentlyContinue)) {
        throw "缺少 $Id，请安装后重新运行首次安装。"
    }
    Write-Host "正在通过 WinGet 安装 $Id，请处理安装程序的许可和权限提示。"
    Invoke-Checked 'winget' (@('install','--id',$Id,'--exact','--source','winget')+$Extra)
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine')+';'+[Environment]::GetEnvironmentVariable('Path','User')+';'+$env:Path
}
function Get-VisualStudioPath {
    if (Test-Path -LiteralPath $vswhere) {
        & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
}
function Get-BasePython {
    $candidates = @()
    if (Get-Command py.exe -ErrorAction SilentlyContinue) {
        $found = & py.exe -3 -c 'import sys;print(sys.executable)' 2>$null
        if (!$LASTEXITCODE -and $found) {$candidates += $found}
    }
    $candidates += Get-Command python.exe -All -ErrorAction SilentlyContinue | Where-Object {$_.Source -notlike '*\WindowsApps\*'} | ForEach-Object {$_.Source}
    $candidates += "$env:LOCALAPPDATA\Programs\Python\Python312\python.exe","$env:ProgramFiles\Python312\python.exe"
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) {
            & $candidate -c 'import sys;sys.exit(not (sys.version_info >= (3,11) and sys.maxsize > 2**32))'
            if (!$LASTEXITCODE) {return $candidate}
        }
    }
}
function Get-OpenCVConfig {
    $locations = @($env:OpenCV_DIR)
    if (Test-Path -LiteralPath $cache) {
        $locations += (Get-Content -LiteralPath $cache | Where-Object {$_ -like 'OpenCV_DIR:PATH=*'}) -replace '^OpenCV_DIR:PATH=',''
    }
    $locations += 'C:\opencv\build',"$root\build\deps\opencv\build"
    foreach ($dir in $locations) {
        if ($dir -and (Test-Path -LiteralPath "$dir\OpenCVConfig.cmake")) {return $dir}
    }
}
function Install-OpenCV {
    $name = 'opencv-4.14.0-windows.exe'
    $sha = '5F266A8B73BED535962D7E861A6457E32A0DD5F463AD0A7CF8707A135469BE63'
    $folder = "$root\build\deps"
    New-Item -Path $folder -ItemType Directory -Force | Out-Null
    $file = "$env:USERPROFILE\Downloads\$name"
    if (!(Test-Path -LiteralPath $file) -or (Get-DeploymentDigest $file) -ne $sha) {
        $file = "$folder\$name"
        if (!(Test-Path -LiteralPath $file) -or (Get-DeploymentDigest $file) -ne $sha) {
            $ProgressPreference = 'SilentlyContinue'
            Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/opencv/opencv/releases/download/4.14.0/$name" -OutFile $file
        }
    }
    if ((Get-DeploymentDigest $file) -ne $sha) {throw 'OpenCV 文件校验失败，已停止安装。'}
    $proc = Start-Process -FilePath $file -ArgumentList ('-y -o"'+$folder+'"') -Wait -PassThru -WindowStyle Hidden
    if ($proc.ExitCode) {throw 'OpenCV 解压失败'}
}
if (![Environment]::Is64BitProcess) {throw '需要 Windows x64 和 64 位 PowerShell'}
if (!$CheckOnly -and (Test-Path -LiteralPath $launcher)) {
    $state = (Start-Process -FilePath $launcher -ArgumentList '--status' -WindowStyle Hidden -Wait -PassThru).ExitCode
    if ($state -eq 0 -or $state -eq 2) {
        if ($BuildOnly) {Start-Process -FilePath $launcher -WindowStyle Hidden;return}
        throw '请先关闭平台，再重新安装。'
    }
}
Write-Host '[1/6] 检查 MSVC、Windows SDK 和 CMake'
$vs = Get-VisualStudioPath
if (!$vs) {
    Install-RequiredTool 'Microsoft.VisualStudio.2022.BuildTools' @('--override','"--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"')
    $vs = Get-VisualStudioPath
}
if (!$vs) {throw '未检测到 MSVC x64。请在 Visual Studio Installer 补装 C++ 桌面开发。'}
if (!(Get-ChildItem "$([Environment]::GetFolderPath('ProgramFilesX86'))\Windows Kits\10\Include\*\um\winsqlite\winsqlite3.h" -ErrorAction SilentlyContinue)) {throw '请通过 Visual Studio Installer 补装 Windows 10/11 SDK。'}
$cmake = (Get-Command cmake.exe -ErrorAction SilentlyContinue).Source
if (!$cmake -and (Test-Path -LiteralPath $cache)) {
    $cmake = (Get-Content -LiteralPath $cache | Where-Object {$_ -like 'CMAKE_COMMAND:INTERNAL=*'}) -replace '^CMAKE_COMMAND:INTERNAL=',''
}
if (!$cmake -or !(Test-Path -LiteralPath $cmake)) {
    Install-RequiredTool 'Kitware.CMake'
    $cmake = (Get-Command cmake.exe).Source
}
Write-Host '[2/6] 检查 Python 虚拟环境'
if (!(Test-Path -LiteralPath $python)) {
    if ($CheckOnly -or $BuildOnly) {throw '请先运行首次安装。'}
    $base = Get-BasePython
    if (!$base) {Install-RequiredTool 'Python.Python.3.12'; $base = Get-BasePython}
    if (!$base) {throw '未找到 Python 3.11 以上 x64 解释器，请重新打开安装窗口。'}
    Invoke-Checked $base @('-m','venv','build/gis-env')
}
if (!$CheckOnly -and !$BuildOnly) {
    Invoke-Checked $python @('-m','pip','install','--only-binary=:all:','-r','requirements-gis.txt','onnx')
}
if (!$BuildOnly) {
    Invoke-Checked $python @('-m','pip','check')
    Invoke-Checked $python @('-c','import sys,streamlit,rasterio,pandas,numpy,PIL,onnxruntime,onnx,requests;assert sys.version_info >= (3,11) and sys.maxsize > 2**32')
}
Write-Host '[3/6] 检查 OpenCV'
$cv = Get-OpenCVConfig
if (!$cv -and !$CheckOnly -and !$NoInstall -and !$BuildOnly) {Install-OpenCV; $cv = Get-OpenCVConfig}
if (!$cv) {throw '未找到 OpenCVConfig.cmake，请设置 OpenCV_DIR。'}
Write-Host '[4/6] 校验模型和教学数据'
if (!$BuildOnly) {
    $extra = @()
    if ($CheckOnly) {$extra = @('--check')}
    Invoke-Checked $python (@('scripts/fetch_models.py')+$extra)
    Invoke-Checked $python (@('scripts/fetch_datasets.py')+$extra)
}
Write-Host '[5/6] 编译 C++ 后端及原生启动器'
if (!$CheckOnly) {
    $options = @('-S','.','-B','build',"-DOpenCV_DIR=$cv",("-DGIS_PACKAGES="+$root.Replace('\','/')+"/build/gis-env/Lib/site-packages"))
    if (!(Test-Path -LiteralPath $cache)) {$options += @('-A','x64')}
    Invoke-Checked $cmake $options
    Invoke-Checked $cmake @('--build','build','--config','Release','--parallel','3','--target','remote_backend','Launcher')
    if (!(Test-Path -LiteralPath $launcher) -or (Get-DeploymentDigest $launcher) -ne (Get-DeploymentDigest 'build/Release/Launcher.exe')) {
        Copy-Item -LiteralPath 'build/Release/Launcher.exe' -Destination $launcher -Force
    }
}
Write-Host '[6/6] 检查运行文件'
foreach ($name in @('Launcher.exe','build/Release/remote_backend.exe','web/index.html','python/gis_app.py','config/teaching.json','build/gis-env/Lib/site-packages/onnxruntime/capi/onnxruntime.dll')) {
    if (!(Test-Path -LiteralPath $name)) {throw "缺少 $name"}
}
if (!(Get-ChildItem 'build/gis-env/Lib/site-packages/rasterio.libs/gdal*.dll' -ErrorAction SilentlyContinue)) {throw '没有找到 GDAL 运行库'}
Write-Host '环境已就绪。双击 Launcher.exe 启动。' -ForegroundColor Green
if ($BuildOnly) {Start-Process -FilePath $launcher -WindowStyle Hidden}
