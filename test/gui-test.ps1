# Chay trong PowerShell (Administrator). Dieu khien cac nut/cong tac that cua giao dien WinUI bang
# UI Automation va kiem tra: chan inbound + tuy chon localhost (qua loopback), moi thao tac giao dien,
# ETW bat tien trinh con song rat ngan, giu chan sau khi thoat, chay cung Windows.
# Can build truoc test\listen.c va test\quick.c vao %TEMP%\AppNetBlockerTest\bin (xem dau moi file .c).
# Ket qua: %TEMP%\AppNetBlockerTest\gui-test.log
$ErrorActionPreference = 'Continue'
$root = Join-Path $env:TEMP 'AppNetBlockerTest'
$log = Join-Path $root 'gui-test.log'
$app = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\AppNetBlocker.exe'
$T = Join-Path $root 'nettest'
$cfg = Join-Path $root 'gui\config.ini'
$url = 'http://www.msftconnecttest.com/connecttest.txt'
$port = 18473
$realDir = Join-Path $env:ProgramData 'AppNetBlocker'
$realDirExisted = Test-Path $realDir
function Log($s) { Add-Content -Path $log -Value $s -Encoding utf8 }
function Check($name, $ok, $detail) { Log ("{0}  {1}  [{2}]" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name, $detail) }
New-Item -ItemType Directory -Force $root, (Split-Path $cfg) | Out-Null
Set-Content -Path $log -Value "start $(Get-Date -Format s)" -Encoding utf8

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class U {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, ref CDS l);
  [StructLayout(LayoutKind.Sequential)] public struct CDS { public IntPtr dwData; public int cbData; public IntPtr lpData; }
  // the hidden controller window (tray, timers); it also accepts test commands
  public static IntPtr Ctl(uint pid) { IntPtr f = IntPtr.Zero;
    EnumWindows((h,l)=>{ uint p; GetWindowThreadProcessId(h, out p); var c=new StringBuilder(256); GetClassName(h,c,256); if (p==pid && c.ToString()=="AppNetBlockerMain") { f=h; return false; } return true; }, IntPtr.Zero); return f; }
  // JSON command through WM_COPYDATA (see HandleTestCommand in src/main.cpp)
  public static void Cmd(IntPtr h, string json) { var cds = new CDS(); cds.dwData = (IntPtr)0x414E4231; cds.cbData = json.Length*2; cds.lpData = Marshal.StringToHGlobalUni(json); SendMessage(h, 0x4A, IntPtr.Zero, ref cds); Marshal.FreeHGlobal(cds.lpData); }
}
'@
$AE = [System.Windows.Automation.AutomationElement]; $TS = [System.Windows.Automation.TreeScope]
function UiRoot($procId) {
    $c = New-Object System.Windows.Automation.AndCondition (
        [System.Windows.Automation.PropertyCondition]::new($AE::ProcessIdProperty, [int]$procId),
        [System.Windows.Automation.PropertyCondition]::new($AE::ClassNameProperty, 'WinUIDesktopWin32WindowClass'))
    $AE::RootElement.FindFirst($TS::Children, $c)
}
# finds a control by AutomationId (x:Name in the markup) or, with -name, by its accessible name
function Ui($id, $name) {
    $prop = if ($id) { $AE::AutomationIdProperty } else { $AE::NameProperty }
    $c = [System.Windows.Automation.PropertyCondition]::new($prop, [string]$(if ($id) { $id } else { $name }))
    for ($i = 0; $i -lt 20; $i++) {
        $e = $script:win.FindFirst($TS::Descendants, $c)
        if ($e) { return $e }
        Start-Sleep -Milliseconds 200
    }
    throw "UI element not found: $id$name"
}
function Press($e, $ms = 700) { $e.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke(); Start-Sleep -Milliseconds $ms }
function Toggle($e, $ms = 700) { $e.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle(); Start-Sleep -Milliseconds $ms }
function Choose($e) { $e.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select(); Start-Sleep -Milliseconds 700 }
function Direction($itemName) {
    $combo = Ui 'DirBox'
    $combo.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern).Expand(); Start-Sleep -Milliseconds 500
    Choose (Ui $null $itemName)
    try { $combo.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern).Collapse() } catch {}
    Start-Sleep -Milliseconds 300
}
function Local { & "$T\curl_t.exe" -s -m 4 -o NUL "http://127.0.0.1:$port/"; return $LASTEXITCODE }
function Net { & "$T\curl_t.exe" -s -m 6 -o NUL $url; return $LASTEXITCODE }
function Filters { (netsh wfp show filters file=- 2>$null | Select-String 'AppNetBlocker: ').Count }
function Cfg { Get-Content $cfg -Raw -Encoding utf8 }
$script:p = $null; $script:win = $null
function StartApp($text) {
    if ($text -ne $null) { Set-Content -Path $cfg -Value $text -Encoding utf8 }
    $script:p = Start-Process $app -ArgumentList '--config', "`"$cfg`"" -PassThru
    $script:win = $null
    for ($i = 0; $i -lt 40 -and -not $script:win; $i++) { Start-Sleep -Milliseconds 500; $script:win = UiRoot $script:p.Id }
    Start-Sleep -Seconds 1
}
function ExitApp { Press (Ui 'ExitBtn') 0; return $script:p.WaitForExit(8000) }     # the real "Thoat" button
function Rule($path, $dir, $children, $loop) { "persist=0`r`n[rule]`r`npath=$path`r`ndir=$dir`r`nchildren=$children`r`nloopback=$loop`r`nenabled=1`r`n" }

try {
    # An installed instance shares the WFP provider with the test: stop it, unless it has rules to lose.
    $running = Get-Process AppNetBlocker -ErrorAction SilentlyContinue
    if ($running) {
        if ((Test-Path "$realDir\config.ini") -and ((Get-Content "$realDir\config.ini" -Raw) -match '\[rule\]')) {
            Log 'ABORT: AppNetBlocker dang chay voi luat that. Hay thoat ung dung truoc khi test.'; throw 'app in use'
        }
        foreach ($r in $running) { [void][U]::PostMessage([U]::Ctl($r.Id), 0x111, [IntPtr]201, [IntPtr]::Zero) }
        Start-Sleep -Seconds 2
        Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Stop-Process -Force
        logman stop AppNetBlockerProcessTrace -ets 2>&1 | Out-Null
    }

    New-Item -ItemType Directory -Force $T | Out-Null
    Copy-Item "$env:SystemRoot\System32\curl.exe" "$T\curl_t.exe" -Force
    Copy-Item "$env:SystemRoot\System32\cmd.exe" "$T\parent_t.exe" -Force
    Copy-Item "$root\bin\listen.exe" "$T\listen_t.exe" -Force
    1..3 | ForEach-Object { Copy-Item "$root\bin\quick.exe" "$T\quick$_.exe" -Force }
    $listener = Start-Process "$T\listen_t.exe" -ArgumentList $port -WindowStyle Hidden -PassThru
    Start-Sleep -Seconds 1
    $r = Local; Check 'baseline: localhost server reachable' ($r -eq 0) "curl=$r"
    $r = Net; Check 'baseline: internet reachable' ($r -eq 0) "curl=$r"

    # ---- run 1: inbound block + localhost option on the SERVER exe
    StartApp (Rule "$T\listen_t.exe" 2 0 0)
    Check 'WinUI window is up (elevated)' ($script:win -ne $null) ''
    $r = Local; Check 'inbound-only, localhost not allowed: incoming connection blocked' ($r -ne 0) "curl=$r"
    Toggle (Ui 'LoopSw')
    $r = Local; Check 'UI: allow localhost -> incoming localhost connection works' ($r -eq 0) "curl=$r"
    Toggle (Ui 'LoopSw')
    Direction 'Chỉ Outbound'
    $r = Local; Check 'UI: direction -> Outbound only: server still accepts connections' ($r -eq 0) "curl=$r"
    Direction 'Cả hai chiều'
    $r = Local; Check 'UI: direction -> Both: incoming blocked again' ($r -ne 0) "curl=$r"
    $c = Cfg; Check 'config saved after UI changes (dir=3, loopback=0)' ($c -match 'dir=3' -and $c -match 'loopback=0') ''
    Press (Ui 'RemoveBtn')
    $stillThere = (Cfg) -match '\[rule\]'
    # the confirmation flyout lives in its own popup window
    $confirm = $AE::RootElement.FindFirst($TS::Descendants, [System.Windows.Automation.PropertyCondition]::new($AE::AutomationIdProperty, 'ConfirmRemoveBtn'))
    Check 'UI: remove asks for confirmation first' ($stillThere -and $confirm -ne $null) ''
    if ($confirm) { Press $confirm }
    $r = Local; $c = Cfg
    Check 'UI: remove rule -> unblocked, rule gone from config' ($r -eq 0 -and $c -notmatch '\[rule\]') "curl=$r filters=$(Filters)"

    Press (Ui 'EmptyPickBtn') 1200       # nothing is blocked now, so the empty-state button is the one on screen
    $q = Ui 'Query'; $q.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('listen_t'); Start-Sleep -Milliseconds 800
    Press (Ui $null 'Chặn ứng dụng') 1500
    $c = Cfg
    Check 'UI: picker dialog adds the running listen_t.exe' ($c -match 'listen_t\.exe' -and $c -match 'dir=3' -and $c -match 'loopback=1') ''
    $r = Local; $f = Filters; Check 'new rule defaults (both directions, localhost allowed): localhost still works' ($r -eq 0 -and $f -eq 4) "curl=$r filters=$f"
    Toggle (Ui $null 'Bật chặn listen_t.exe')
    $f = Filters; Check 'UI: switch off -> filters removed, rule kept' ($f -eq 0 -and (Cfg) -match 'enabled=0') "filters=$f"
    Toggle (Ui $null 'Bật chặn listen_t.exe')
    $f = Filters; Check 'UI: switch on -> filters back' ($f -eq 4 -and (Cfg) -match 'enabled=1') "filters=$f"
    $ok = ExitApp
    logman query AppNetBlockerProcessTrace -ets 2>&1 | Out-Null; $etwGone = $LASTEXITCODE -ne 0
    Check 'UI: Exit quits cleanly, ETW session stopped, non-persistent filters removed' ($ok -and $etwGone -and (Filters) -eq 0) "exited=$ok etwGone=$etwGone filters=$(Filters)"

    # ---- run 2: outbound + localhost option on the CLIENT exe, persistence
    StartApp (Rule "$T\curl_t.exe" 1 0 0)
    $a = Local; $b = Net; Check 'outbound-only, localhost not allowed: client blocked to localhost and internet' ($a -ne 0 -and $b -ne 0) "local=$a net=$b"
    Toggle (Ui 'LoopSw')
    $a = Local; $b = Net; Check 'UI: allow localhost -> localhost works, internet still blocked' ($a -eq 0 -and $b -ne 0) "local=$a net=$b"
    Direction 'Chỉ Inbound'
    $b = Net; Check 'UI: direction -> Inbound only: outbound internet works' ($b -eq 0) "net=$b"
    Direction 'Chỉ Outbound'
    Toggle (Ui 'PersistSw')
    $ok = ExitApp; $b = Net
    Check 'UI: persist on -> still blocked after Exit' ($ok -and $b -ne 0 -and (Filters) -gt 0 -and (Cfg) -match 'persist=1') "exited=$ok net=$b filters=$(Filters)"
    StartApp $null
    Toggle (Ui 'PersistSw')
    $ok = ExitApp; $b = Net
    Check 'UI: persist off -> unblocked after Exit' ($ok -and $b -eq 0 -and (Filters) -eq 0) "exited=$ok net=$b filters=$(Filters)"

    # ---- run 3: child processes
    StartApp (Rule "$T\parent_t.exe" 3 1 1)
    foreach ($i in 1..3) { & "$T\parent_t.exe" /c "$T\quick$i.exe" }
    Start-Sleep -Seconds 2
    $c = Cfg; $n = ([regex]::Matches($c, '(?m)^child=.*quick\d\.exe')).Count; $f = Filters
    Check 'ETW: 3 instantly-exiting child exes all learned and blocked (each run once)' ($n -eq 3 -and $f -eq 16) "learned=$n filters=$f"
    Toggle (Ui $null 'quick1.exe')
    $c = Cfg; $f = Filters
    Check 'UI: untick a child exe -> that exe is no longer blocked' ($c -match '(?m)^xchild=.*quick1' -and $f -eq 12) "filters=$f"
    Choose (Ui $null 'Không chặn tiến trình con')
    $c = Cfg; $f = Filters
    Check 'UI: child mode -> none: only the app itself stays blocked' ($c -notmatch '(?m)^child=' -and $c -match 'children=0' -and $f -eq 4) "filters=$f"
    # X button: to the tray, window destroyed, blocking continues; then back
    $script:win.GetCurrentPattern([System.Windows.Automation.WindowPattern]::Pattern).Close(); Start-Sleep -Seconds 2
    $script:p.Refresh(); $f = Filters
    Check 'UI: X button -> stays in the tray, still blocking' (-not $script:p.HasExited -and (UiRoot $script:p.Id) -eq $null -and $f -eq 4) "filters=$f"
    [U]::Cmd([U]::Ctl($script:p.Id), '{"cmd":"show"}'); Start-Sleep -Seconds 3
    $script:win = UiRoot $script:p.Id
    Check 'window can be opened again from the tray' ($script:win -ne $null) ''
    [void](ExitApp)

    # ---- run 4: start with Windows (scheduled task)
    StartApp "persist=0`r`n"
    Toggle (Ui 'AutoSw') 4000
    $xml = (schtasks /query /tn AppNetBlocker /xml 2>$null) -join "`n"
    Check 'UI: autostart on -> task created (elevated, --tray, allowed on battery, no time limit)' `
        ($xml -match [regex]::Escape($app) -and $xml -match '--tray' -and $xml -match 'HighestAvailable' -and $xml -match '<DisallowStartIfOnBatteries>false' -and $xml -match 'PT0S') "xmlLen=$($xml.Length)"
    [void](ExitApp)
    schtasks /run /tn AppNetBlocker 2>&1 | Out-Null
    Start-Sleep -Seconds 5
    $tp = Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Select-Object -First 1
    $th = if ($tp) { [U]::Ctl($tp.Id) } else { [IntPtr]::Zero }
    Check 'task run -> app starts in the tray without a window' ($tp -and $th -ne [IntPtr]::Zero -and (UiRoot $tp.Id) -eq $null) "running=$([bool]$tp)"
    if ($tp) { [U]::Cmd($th, '{"cmd":"autostart","value":0}'); Start-Sleep -Seconds 4 }
    schtasks /query /tn AppNetBlocker 2>$null | Out-Null; $gone = $LASTEXITCODE -ne 0
    Check 'autostart off -> task removed' $gone ''
    if ($tp) { [U]::Cmd($th, '{"cmd":"exit"}'); [void]$tp.WaitForExit(8000) }
} catch {
    Log "EXCEPTION: $_"
} finally {
    Get-Process AppNetBlocker -ErrorAction SilentlyContinue | Stop-Process -Force
    logman stop AppNetBlockerProcessTrace -ets 2>&1 | Out-Null
    if ($listener) { Stop-Process -Id $listener.Id -Force -ErrorAction SilentlyContinue }
    $c = Start-Process $app -ArgumentList '--cleanup', '--quiet' -PassThru -Wait
    schtasks /query /tn AppNetBlocker 2>$null | Out-Null; $noTask = $LASTEXITCODE -ne 0
    Check 'final cleanup: no filters, no task' ($c.ExitCode -eq 0 -and (Filters) -eq 0 -and $noTask) "exit=$($c.ExitCode) filters=$(Filters)"
    if (-not $realDirExisted -and (Test-Path $realDir)) { Remove-Item $realDir -Recurse -Force }
    Log 'DONE'
}
Get-Content $log
