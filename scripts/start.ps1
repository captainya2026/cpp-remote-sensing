$ErrorActionPreference='Stop'
$root = Split-Path -Parent $PSScriptRoot
if (Test-Path -LiteralPath "$root\Launcher.exe") {
    & "$PSScriptRoot\setup.ps1" -BuildOnly
} else {
    & "$PSScriptRoot\setup.ps1"
    Start-Process -FilePath "$root\Launcher.exe" -WindowStyle Hidden
}
