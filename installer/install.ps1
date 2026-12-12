# Cài AppNetBlocker vào Program Files, tạo lối tắt Start Menu và mục gỡ cài đặt trong Settings.
# Chạy: chuột phải > Run with PowerShell, hoặc chạy install.bat. Tự xin quyền Administrator.
param([switch]$NoLaunch)
$ErrorActionPreference = 'Stop'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if ($NoLaunch) { $argList += '-NoLaunch' }
    Start-Process powershell -Verb RunAs -ArgumentList $argList
    return
}

$src = Join-Path (Split-Path -Parent $PSScriptRoot) 'build'
$files = 'AppNetBlocker.exe', 'Microsoft.WindowsAppRuntime.Bootstrap.dll'
foreach ($f in $files) { if (-not (Test-Path (Join-Path $src $f))) { throw "Thiếu $f trong $src. Hãy chạy build.bat trước." } }

$dir = Join-Path $env:ProgramFiles 'AppNetBlocker'
$exe = Join-Path $dir 'AppNetBlocker.exe'
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\AppNetBlocker.lnk'
$reg = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\AppNetBlocker'

# Một bản đang chạy sẽ khoá file. Luật chặn đang lưu trong Windows không bị ảnh hưởng.
if (Get-Process AppNetBlocker -ErrorAction SilentlyContinue) {
    Get-Process AppNetBlocker | Stop-Process -Force
    Start-Sleep -Seconds 1
    cmd /c 'logman stop AppNetBlockerProcessTrace -ets >nul 2>nul'
}

New-Item -ItemType Directory -Force $dir | Out-Null
foreach ($f in $files) { Copy-Item (Join-Path $src $f) $dir -Force }
Copy-Item (Join-Path $PSScriptRoot 'uninstall.ps1') $dir -Force

$shell = New-Object -ComObject WScript.Shell
$s = $shell.CreateShortcut($lnk)
$s.TargetPath = $exe
$s.WorkingDirectory = $dir
$s.Description = 'Chặn mạng theo ứng dụng'
$s.Save()

$version = (Get-Item $exe).VersionInfo.ProductVersion
$sizeKb = [int]((Get-ChildItem $dir -File | Measure-Object Length -Sum).Sum / 1KB)
New-Item -Path $reg -Force | Out-Null
Set-ItemProperty $reg -Name DisplayName -Value 'AppNetBlocker'
Set-ItemProperty $reg -Name DisplayVersion -Value $version
Set-ItemProperty $reg -Name DisplayIcon -Value $exe
Set-ItemProperty $reg -Name InstallLocation -Value $dir
Set-ItemProperty $reg -Name UninstallString -Value "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$dir\uninstall.ps1`""
Set-ItemProperty $reg -Name EstimatedSize -Value $sizeKb -Type DWord
Set-ItemProperty $reg -Name NoModify -Value 1 -Type DWord
Set-ItemProperty $reg -Name NoRepair -Value 1 -Type DWord

# Tác vụ "chạy cùng Windows" (nếu đã bật ở bản khác) phải trỏ tới bản vừa cài.
$task = (cmd /c 'schtasks /query /tn AppNetBlocker /xml 2>nul') -join "`n"
if ($task -and $task -notmatch [regex]::Escape($exe)) { cmd /c 'schtasks /delete /f /tn AppNetBlocker >nul 2>nul'; Write-Host 'Đã xoá tác vụ khởi động cũ; bật lại "Chạy cùng Windows" trong ứng dụng nếu cần.' }

if (-not (Get-AppxPackage -Name 'Microsoft.WindowsAppRuntime.1.7' | Where-Object Architecture -eq 'X64')) {
    Write-Warning 'Máy chưa có Windows App Runtime 1.7; ứng dụng sẽ hướng dẫn cài khi mở lần đầu.'
}

Write-Host "Đã cài AppNetBlocker $version vào $dir"
if (-not $NoLaunch) { Start-Process $exe }
