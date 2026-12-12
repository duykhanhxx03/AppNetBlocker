$ErrorActionPreference = 'Continue'
# Chay trong PowerShell (Administrator). Ket qua ghi vao %TEMP%\AppNetBlockerTest\test.log
$root = Join-Path $env:TEMP 'AppNetBlockerTest'
New-Item -ItemType Directory -Force $root | Out-Null
$log = Join-Path $root 'test.log'
$app = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\AppNetBlocker.exe'
$T = Join-Path $root 'nettest'
$T2 = Join-Path $root 'nettest_other'
$cfg = Join-Path $root 'test-config.ini'
$url = 'http://www.msftconnecttest.com/connecttest.txt'
function Log($s) { Add-Content -Path $log -Value $s -Encoding utf8 }
Set-Content -Path $log -Value "start $(Get-Date -Format s)" -Encoding utf8

try {
    New-Item -ItemType Directory -Force $T, $T2 | Out-Null
    Copy-Item "$env:SystemRoot\System32\curl.exe" "$T\curl_t.exe" -Force
    Copy-Item "$env:SystemRoot\System32\curl.exe" "$T2\curl_o.exe" -Force
    Copy-Item "$env:SystemRoot\System32\cmd.exe" "$T\parent_t.exe" -Force

    function Fetch($exe) { & $exe -s -m 6 -o NUL $url; return $LASTEXITCODE }
    function ViaParent($exe) { & "$T\parent_t.exe" /c "`"$exe`" -s -m 6 -o NUL $url"; return $LASTEXITCODE }
    function StartApp($text) {
        Set-Content -Path $cfg -Value $text -Encoding utf8
        Start-Process $app -ArgumentList '--config', "`"$cfg`"", '--tray'
        Start-Sleep -Seconds 3
    }
    function StopApp {
        Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Milliseconds 800
        logman stop AppNetBlockerProcessTrace -ets 2>&1 | Out-Null
    }

    Log "baseline direct curl_t (expect 0): $(Fetch "$T\curl_t.exe")"

    # --- phase 1: rule on the parent only, children = same folder, both directions
    StartApp "persist=0`r`n[rule]`r`npath=$T\parent_t.exe`r`ndir=3`r`nchildren=1`r`nloopback=1`r`nenabled=1`r`n"
    Log "P1 app running: $([bool](Get-Process AppNetBlocker -ErrorAction SilentlyContinue))"
    Log "P1 etw session: $((logman query AppNetBlockerProcessTrace -ets 2>&1 | Select-String 'Running|Status') -join ' | ')"
    Log "P1 child via parent, 1st run (race possible): $(ViaParent "$T\curl_t.exe")"
    Start-Sleep -Seconds 1
    Log "P1 config after 1st run:`n$(Get-Content $cfg -Raw)"
    Log "P1 child via parent, 2nd run (expect non-zero): $(ViaParent "$T\curl_t.exe")"
    Log "P1 other-folder child via parent (expect 0): $(ViaParent "$T2\curl_o.exe")"
    Start-Sleep -Seconds 1
    Log "P1 config at end:`n$(Get-Content $cfg -Raw)"
    StopApp
    Log "P1 after kill, persist=0 filters linger until next start; direct curl_t: $(Fetch "$T\curl_t.exe")"

    # --- phase 2: all children
    StartApp "persist=0`r`n[rule]`r`npath=$T\parent_t.exe`r`ndir=3`r`nchildren=2`r`nloopback=1`r`nenabled=1`r`n"
    Log "P2 other-folder child, 1st run: $(ViaParent "$T2\curl_o.exe")"
    Start-Sleep -Seconds 1
    Log "P2 other-folder child, 2nd run (expect non-zero): $(ViaParent "$T2\curl_o.exe")"
    Log "P2 config:`n$(Get-Content $cfg -Raw)"
    StopApp

    # --- phase 3: direction, persistent filters
    StartApp "persist=1`r`n[rule]`r`npath=$T\curl_t.exe`r`ndir=2`r`nchildren=0`r`nloopback=1`r`nenabled=1`r`n"
    Log "P3 inbound-only, outbound request (expect 0): $(Fetch "$T\curl_t.exe")"
    StopApp
    StartApp "persist=1`r`n[rule]`r`npath=$T\curl_t.exe`r`ndir=1`r`nchildren=0`r`nloopback=1`r`nenabled=1`r`n"
    Log "P3 outbound-only (expect non-zero): $(Fetch "$T\curl_t.exe")"
    Log "P3 unrelated exe (expect 0): $(Fetch "$T2\curl_o.exe")"
    StopApp
    Log "P3 persist=1 after app killed (expect non-zero): $(Fetch "$T\curl_t.exe")"
    Log "P3 our filters present: $((netsh wfp show filters file=- 2>$null | Select-String 'AppNetBlocker: ').Count)"

    # --- cleanup
    $p = Start-Process $app -ArgumentList '--cleanup', '--quiet' -PassThru -Wait
    Log "cleanup exit code: $($p.ExitCode)"
    Log "after cleanup direct curl_t (expect 0): $(Fetch "$T\curl_t.exe")"
    Log "after cleanup filters left: $((netsh wfp show filters file=- 2>$null | Select-String 'AppNetBlocker').Count)"
} catch {
    Log "EXCEPTION: $_"
} finally {
    Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Stop-Process -Force
    logman stop AppNetBlockerProcessTrace -ets 2>&1 | Out-Null
    Log 'DONE'
}
Get-Content $log

