# Gỡ AppNetBlocker: gỡ toàn bộ luật chặn khỏi Windows, xoá tác vụ khởi động, lối tắt, file và cấu hình.
# Được gọi từ Settings > Apps > Installed apps. Tự xin quyền Administrator.
$ErrorActionPreference = 'Continue'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`""
    return
}

$dir = Join-Path $env:ProgramFiles 'AppNetBlocker'
$exe = Join-Path $dir 'AppNetBlocker.exe'

Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
logman stop AppNetBlockerProcessTrace -ets 2>&1 | Out-Null

# Quan trọng: gỡ luật chặn trước khi xoá file, nếu không các ứng dụng sẽ bị chặn mãi.
if (Test-Path $exe) { Start-Process $exe -ArgumentList '--cleanup', '--quiet' -Wait }
schtasks /delete /f /tn AppNetBlocker 2>&1 | Out-Null

Remove-Item (Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\AppNetBlocker.lnk') -Force -ErrorAction SilentlyContinue
Remove-Item 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\AppNetBlocker' -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $env:ProgramData 'AppNetBlocker') -Recurse -Force -ErrorAction SilentlyContinue

# Script này nằm trong thư mục cần xoá, nên rời khỏi đó trước.
Set-Location $env:TEMP
Remove-Item $dir -Recurse -Force -ErrorAction SilentlyContinue
Write-Host 'Đã gỡ AppNetBlocker.'
Start-Sleep -Seconds 2
