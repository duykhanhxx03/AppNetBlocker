// AppNetBlocker - chặn mạng theo ứng dụng (kể cả tiến trình con) bằng WFP.
//
// User interface: WinUI 3 (Windows App SDK), written with C++/WinRT. There is
// no XAML compiler in this build: the markup below is parsed at run time with
// XamlReader and the controls are wired up in code.
//
// A hidden Win32 "controller" window owns everything that must keep working
// while the WinUI window is closed to the tray: tray icon, the scan timer and
// ETW notifications.
#include "common.h"
#undef GetCurrentTime
#include <commdlg.h>
#include <shellapi.h>
#include <robuffer.h>
#define SECURITY_WIN32
#include <security.h>
#include <MddBootstrap.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Microsoft.UI.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <microsoft.ui.xaml.window.h>

#include <algorithm>
#include <map>
#include <memory>

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using winrt::Microsoft::UI::Xaml::Markup::XamlReader;
namespace Media = winrt::Microsoft::UI::Xaml::Media;
namespace Windowing = winrt::Microsoft::UI::Windowing;

enum { IDM_SHOW = 200, IDM_EXIT };
static const UINT WM_TRAY = WM_APP + 1;
static const UINT WM_SHOWME = WM_APP + 2;
static const UINT WM_ETW = WM_APP + 3;
static const UINT WM_HIDEUI = WM_APP + 4;
static const ULONG_PTR COPYDATA_CMD = 0x414E4231;   // "ANB1": a command sent by the test scripts
static const UINT_PTR TIMER_SCAN = 1;
static const wchar_t APP_NAME[] = L"AppNetBlocker";
static const wchar_t CTL_CLASS[] = L"AppNetBlockerMain";
static const wchar_t TASK_NAME[] = L"AppNetBlocker";

static HINSTANCE g_inst;
static HWND g_ctl;                     // hidden controller window
static HICON g_icon, g_iconSmall;
static bool g_startHidden = false;
static bool g_trayNoticeShown = false;
static bool g_autostart = false;
static DWORD g_engineError = 0;
static UINT g_taskbarCreated;
static Config g_cfg;
static std::wstring g_cfgPath, g_selfPath;
static std::wstring g_sel;             // path of the rule shown in the settings pane

static void Save() { SaveConfig(g_cfgPath, g_cfg); }
static void Refresh();
static void ShowMessage(const std::wstring& text);
static void DoExit();

// ------------------------------------------------------------ helpers

static DWORD RunHidden(std::wstring cmd) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return (DWORD)-1;
    WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static std::wstring FriendlyError(DWORD e) {
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return L"Không tìm thấy file exe này.";
    if (e == ERROR_NOT_READY || e == ERROR_ACCESS_DENIED) return L"Cần chạy bằng quyền Administrator.";
    return ErrorText(e);
}

// "Google Chrome" for chrome.exe: the FileDescription from the version
// resource, or the file name when there is none.
static std::wstring AppTitle(const std::wstring& path) {
    static std::map<std::wstring, std::wstring> cache;
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    std::wstring title;
    DWORD handle = 0, size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size) {
        std::vector<BYTE> buf(size);
        struct LangCp { WORD lang, cp; }* tr = nullptr;
        UINT len = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, size, buf.data()) &&
            VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) && len >= sizeof(LangCp)) {
            wchar_t key[64];
            swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->lang, tr->cp);
            wchar_t* text = nullptr;
            if (VerQueryValueW(buf.data(), key, (void**)&text, &len) && text && len > 1) title = text;
        }
    }
    while (!title.empty() && iswspace(title.back())) title.pop_back();
    if (title.empty()) title = FileNameOf(path);
    cache[path] = title;
    return title;
}

static void OpenFileLocation(const std::wstring& path) {
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

// Parses a flat JSON object {"key": "string" | number, ...} (test commands).
static std::map<std::wstring, std::wstring> ParseFlat(const std::wstring& j) {
    std::map<std::wstring, std::wstring> m;
    size_t i = 0, n = j.size();
    auto ws = [&] { while (i < n && iswspace(j[i])) i++; };
    auto str = [&]() {
        std::wstring o;
        for (i++; i < n && j[i] != L'"'; i++) {
            if (j[i] != L'\\' || i + 1 >= n) { o += j[i]; continue; }
            wchar_t c = j[++i];
            if (c == L'n') o += L'\n';
            else if (c == L't') o += L'\t';
            else if (c == L'u' && i + 4 < n) { o += (wchar_t)wcstoul(j.substr(i + 1, 4).c_str(), nullptr, 16); i += 4; }
            else o += c;
        }
        i++;
        return o;
    };
    ws();
    if (i >= n || j[i] != L'{') return m;
    i++;
    for (;;) {
        ws();
        if (i >= n || j[i] != L'"') break;
        std::wstring key = str();
        ws();
        if (i >= n || j[i] != L':') break;
        i++;
        ws();
        std::wstring val;
        if (i < n && j[i] == L'"') val = str();
        else {
            size_t s = i;
            while (i < n && j[i] != L',' && j[i] != L'}') i++;
            val = j.substr(s, i - s);
            while (!val.empty() && iswspace(val.back())) val.pop_back();
        }
        m[key] = val;
        ws();
        if (i < n && j[i] == L',') { i++; continue; }
        break;
    }
    return m;
}

// ------------------------------------------------------------ run at logon (scheduled task, elevated)

static std::wstring SchTasks() {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return L"\"" + std::wstring(sys) + L"\\schtasks.exe\"";
}
static bool AutostartExists() {
    return RunHidden(SchTasks() + L" /query /tn \"" + TASK_NAME + L"\"") == 0;
}
static std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'&') o += L"&amp;";
        else if (c == L'<') o += L"&lt;";
        else if (c == L'>') o += L"&gt;";
        else if (c == L'"') o += L"&quot;";
        else o += c;
    }
    return o;
}
static bool AutostartSet(bool on) {
    if (!on) return RunHidden(SchTasks() + L" /delete /f /tn \"" + TASK_NAME + L"\"") == 0;

    wchar_t user[512] = L"";
    ULONG n = ARRAYSIZE(user);
    if (!GetUserNameExW(NameSamCompatible, user, &n)) return false;
    std::wstring u = XmlEscape(user);
    // Written as XML because "schtasks /create /sc onlogon" would refuse to
    // start on battery power and would stop the task after 3 days.
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + u + L"</UserId></LogonTrigger></Triggers>\r\n"
        L"<Principals><Principal id=\"Author\"><UserId>" + u + L"</UserId>"
        L"<LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Enabled>true</Enabled></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>" + XmlEscape(g_selfPath) +
        L"</Command><Arguments>--tray</Arguments></Exec></Actions>\r\n</Task>\r\n";

    wchar_t tmpDir[MAX_PATH], tmpFile[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpDir);
    if (!GetTempFileNameW(tmpDir, L"anb", 0, tmpFile)) return false;
    HANDLE h = CreateFileW(tmpFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    const wchar_t bom = 0xFEFF;
    WriteFile(h, &bom, sizeof(bom), &w, nullptr);
    WriteFile(h, xml.data(), (DWORD)(xml.size() * sizeof(wchar_t)), &w, nullptr);
    CloseHandle(h);
    DWORD code = RunHidden(SchTasks() + L" /create /f /tn \"" + TASK_NAME + L"\" /xml \"" + tmpFile + L"\"");
    DeleteFileW(tmpFile);
    return code == 0;
}

// ------------------------------------------------------------ commands (used by the UI and by the test hook)

static void ReapplyAll() {
    for (Rule& r : g_cfg.rules) ApplyRule(r, g_cfg.persist);
}

static void Scan(bool poll) {
    std::vector<size_t> dirty;
    if (!TrackerScan(g_cfg, g_selfPath, dirty, poll)) return;
    for (size_t i : dirty) ApplyRule(g_cfg.rules[i], g_cfg.persist);
    Save();
    Refresh();
}

static Rule* FindRule(const std::wstring& path) {
    for (Rule& r : g_cfg.rules) if (IEq(r.path, path)) return &r;
    return nullptr;
}

static void CmdAdd(std::wstring path) {
    if (path.empty()) return;
    wchar_t full[32768];
    if (GetFullPathNameW(path.c_str(), ARRAYSIZE(full), full, nullptr)) path = full;
    if (GetLongPathNameW(path.c_str(), full, ARRAYSIZE(full))) path = full;

    if (IEq(path, g_selfPath)) { ShowMessage(L"Không thể chặn chính AppNetBlocker."); return; }
    if (Rule* existing = FindRule(path)) { g_sel = existing->path; Refresh(); return; }

    Rule r;
    r.path = path;
    g_cfg.rules.push_back(r);
    Rule& added = g_cfg.rules.back();
    ApplyRule(added, g_cfg.persist);
    Save();
    g_sel = added.path;
    if (added.lastError) ShowMessage(L"Không tạo được luật chặn cho " + FileNameOf(path) + L": " + FriendlyError(added.lastError));
    Refresh();
    Scan(true);
}

static void CmdRemove(const std::wstring& path) {
    for (size_t i = 0; i < g_cfg.rules.size(); i++) {
        if (!IEq(g_cfg.rules[i].path, path)) continue;
        g_cfg.rules[i].enabled = false;
        ApplyRule(g_cfg.rules[i], g_cfg.persist);          // deletes its filters
        g_cfg.rules.erase(g_cfg.rules.begin() + i);
        break;
    }
    Save();
    Refresh();
}

static void CmdSet(const std::wstring& path, const std::wstring& key, int value) {
    Rule* r = FindRule(path);
    if (!r) return;
    if (key == L"enabled") r->enabled = value != 0;
    else if (key == L"loopback") r->allowLoopback = value != 0;
    else if (key == L"dir" && value >= DIR_OUT && value <= DIR_BOTH) r->dir = value;
    else if (key == L"children" && value >= CHILD_NONE && value <= CHILD_ALL) {
        r->childMode = value;
        // drop learned children that no longer apply; keep the user's exclusions
        r->children.erase(std::remove_if(r->children.begin(), r->children.end(),
                          [&](const ChildExe& c) { return !c.excluded && !ChildQualifies(*r, c.path); }), r->children.end());
    } else return;
    ApplyRule(*r, g_cfg.persist);
    Save();
    Refresh();
    if (key == L"children" || key == L"enabled") Scan(true);
}

static void CmdKid(const std::wstring& path, const std::wstring& kid, bool blocked) {
    Rule* r = FindRule(path);
    if (!r) return;
    for (ChildExe& c : r->children) if (IEq(c.path, kid)) c.excluded = !blocked;
    ApplyRule(*r, g_cfg.persist);
    Save();
    Refresh();
}

static void CmdPersist(bool on) {
    g_cfg.persist = on;
    ReapplyAll();
    Save();
    Refresh();
}

static void CmdAutostart(bool on) {
    if (AutostartSet(on)) g_autostart = on;
    else ShowMessage(L"Không thay đổi được tác vụ khởi động cùng Windows.");
    Refresh();
}

// ------------------------------------------------------------ icons

static Media::ImageSource IconToImage(HICON icon, int size) {
    if (!icon) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) { DeleteDC(dc); return nullptr; }
    HGDIOBJ old = SelectObject(dc, dib);
    DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
    GdiFlush();

    BYTE* px = (BYTE*)bits;
    const size_t count = (size_t)size * size;
    bool anyAlpha = false;
    for (size_t i = 0; i < count && !anyAlpha; i++) anyAlpha = px[i * 4 + 3] != 0;
    if (!anyAlpha)                                   // old icon without an alpha channel
        for (size_t i = 0; i < count; i++) if (px[i * 4] | px[i * 4 + 1] | px[i * 4 + 2]) px[i * 4 + 3] = 255;

    Media::Imaging::WriteableBitmap bmp(size, size);
    BYTE* dst = nullptr;
    if (auto access = bmp.PixelBuffer().try_as<::Windows::Storage::Streams::IBufferByteAccess>(); access && SUCCEEDED(access->Buffer(&dst)))
        memcpy(dst, px, count * 4);
    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    return bmp;
}

static Media::ImageSource ExeIcon(const std::wstring& path) {
    static std::map<std::wstring, Media::ImageSource> cache;
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    SHFILEINFOW fi{};
    Media::ImageSource img{ nullptr };
    if (SHGetFileInfoW(path.c_str(), 0, &fi, sizeof(fi), SHGFI_ICON | SHGFI_LARGEICON) && fi.hIcon) {
        img = IconToImage(fi.hIcon, GetSystemMetrics(SM_CXICON));
        DestroyIcon(fi.hIcon);
    }
    cache.insert_or_assign(path, img);
    return img;
}

// ------------------------------------------------------------ markup

#define XMLNS L" xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\" xmlns:x=\"http://schemas.microsoft.com/winfx/2006/xaml\""
#define CARD L" Background=\"{ThemeResource CardBackgroundFillColorDefaultBrush}\" BorderBrush=\"{ThemeResource CardStrokeColorDefaultBrush}\" BorderThickness=\"1\" CornerRadius=\"4\""
#define SECONDARY L" Foreground=\"{ThemeResource TextFillColorSecondaryBrush}\""

static const wchar_t ROOT_XAML[] =
LR"x(<Grid)x" XMLNS LR"x(>
  <Grid.RowDefinitions>
    <RowDefinition Height="48"/><RowDefinition Height="Auto"/><RowDefinition Height="Auto"/><RowDefinition Height="*"/><RowDefinition Height="Auto"/>
  </Grid.RowDefinitions>

  <StackPanel x:Name="TitleBar" Orientation="Horizontal" Spacing="12" Padding="16,0,0,0" Background="Transparent">
    <Image x:Name="TitleIcon" Width="16" Height="16" VerticalAlignment="Center"/>
    <TextBlock Text="AppNetBlocker" Style="{StaticResource CaptionTextBlockStyle}" VerticalAlignment="Center"/>
  </StackPanel>

  <Grid Grid.Row="1" Padding="28,8,28,16" ColumnSpacing="8">
    <Grid.ColumnDefinitions><ColumnDefinition Width="*"/><ColumnDefinition Width="Auto"/><ColumnDefinition Width="Auto"/></Grid.ColumnDefinitions>
    <StackPanel>
      <TextBlock Text="Chặn mạng theo ứng dụng" Style="{StaticResource TitleTextBlockStyle}"/>
      <TextBlock x:Name="Subtitle")x" SECONDARY LR"x(/>
    </StackPanel>
    <Button x:Name="AddBtn" Grid.Column="1" VerticalAlignment="Center">
      <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE8E5;" FontSize="16"/><TextBlock Text="Duyệt file .exe"/></StackPanel>
    </Button>
    <Button x:Name="PickBtn" Grid.Column="2" VerticalAlignment="Center" Style="{StaticResource AccentButtonStyle}">
      <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE710;" FontSize="16"/><TextBlock Text="Chặn một ứng dụng"/></StackPanel>
    </Button>
  </Grid>

  <StackPanel Grid.Row="2" Padding="28,0,28,0">
    <InfoBar x:Name="EngineBar" Severity="Error" IsClosable="False" Title="Chưa chặn được gì" Margin="0,0,0,12"/>
    <InfoBar x:Name="MsgBar" Severity="Warning" Margin="0,0,0,12"/>
  </StackPanel>

  <Grid Grid.Row="3" Padding="28,0,28,0" ColumnSpacing="16">
    <Grid.ColumnDefinitions><ColumnDefinition Width="*"/><ColumnDefinition Width="440"/></Grid.ColumnDefinitions>

    <Border x:Name="ListCard")x" CARD LR"x( Padding="4">
      <Grid>
        <ListView x:Name="RuleList" SelectionMode="Single"/>
        <StackPanel x:Name="Empty" VerticalAlignment="Center" HorizontalAlignment="Center" Spacing="8" MaxWidth="440" Margin="24">
          <FontIcon Glyph="&#xE774;" FontSize="44" Foreground="{ThemeResource TextFillColorTertiaryBrush}"/>
          <TextBlock Text="Chưa chặn ứng dụng nào" Style="{StaticResource SubtitleTextBlockStyle}" HorizontalAlignment="Center"/>
          <TextBlock TextWrapping="Wrap" TextAlignment="Center")x" SECONDARY LR"x(
                     Text="Chọn một ứng dụng để cắt mạng của nó cùng các tiến trình con. Bạn có thể bật lại bất cứ lúc nào."/>
          <StackPanel Orientation="Horizontal" Spacing="8" HorizontalAlignment="Center" Margin="0,12,0,0">
            <Button x:Name="EmptyPickBtn" Style="{StaticResource AccentButtonStyle}">
              <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE71D;" FontSize="16"/><TextBlock Text="Chọn ứng dụng đang chạy"/></StackPanel>
            </Button>
            <Button x:Name="EmptyAddBtn">
              <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE8E5;" FontSize="16"/><TextBlock Text="Duyệt file .exe"/></StackPanel>
            </Button>
          </StackPanel>
        </StackPanel>
      </Grid>
    </Border>

    <Grid x:Name="RightPane" Grid.Column="1">
      <TextBlock x:Name="DetailEmpty" TextWrapping="Wrap" TextAlignment="Center" VerticalAlignment="Center" Margin="32")x" SECONDARY LR"x(
                 Text="Chọn một ứng dụng trong danh sách để chỉnh hướng chặn và tiến trình con."/>
      <ScrollViewer x:Name="Detail" VerticalScrollBarVisibility="Auto">
        <StackPanel Spacing="4" Padding="0,0,14,0">

          <Border)x" CARD LR"x( Padding="16">
            <Grid ColumnSpacing="14">
              <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/></Grid.ColumnDefinitions>
              <Image x:Name="DIcon" Width="40" Height="40" VerticalAlignment="Center"/>
              <StackPanel Grid.Column="1" VerticalAlignment="Center">
                <TextBlock x:Name="DName" Style="{StaticResource SubtitleTextBlockStyle}" TextWrapping="Wrap"/>
                <TextBlock x:Name="DPath" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="Wrap" IsTextSelectionEnabled="True")x" SECONDARY LR"x(/>
                <HyperlinkButton x:Name="OpenFolderBtn" Content="Mở vị trí file" Padding="0" Margin="0,4,0,0" FontSize="12"/>
              </StackPanel>
            </Grid>
          </Border>
          <InfoBar x:Name="DErr" Severity="Error" IsClosable="False" Title="Luật chưa có hiệu lực"/>

          <Border)x" CARD LR"x( Padding="16,14">
            <Grid ColumnSpacing="16">
              <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/><ColumnDefinition Width="Auto"/></Grid.ColumnDefinitions>
              <FontIcon Glyph="&#xE8AB;" FontSize="20" VerticalAlignment="Center"/>
              <StackPanel Grid.Column="1" VerticalAlignment="Center">
                <TextBlock Text="Hướng chặn"/>
                <TextBlock x:Name="DirHint" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="Wrap")x" SECONDARY LR"x(/>
              </StackPanel>
              <ComboBox x:Name="DirBox" Grid.Column="2" VerticalAlignment="Center" MinWidth="140">
                <x:String>Cả hai chiều</x:String><x:String>Chỉ Outbound</x:String><x:String>Chỉ Inbound</x:String>
              </ComboBox>
            </Grid>
          </Border>

          <Border)x" CARD LR"x( Padding="16,14">
            <Grid ColumnSpacing="16">
              <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/><ColumnDefinition Width="Auto"/></Grid.ColumnDefinitions>
              <FontIcon Glyph="&#xE7F4;" FontSize="20" VerticalAlignment="Center"/>
              <StackPanel Grid.Column="1" VerticalAlignment="Center">
                <TextBlock Text="Cho phép kết nối nội bộ (localhost)" TextWrapping="Wrap"/>
                <TextBlock Text="Nhiều ứng dụng tự giao tiếp qua 127.0.0.1." Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="Wrap")x" SECONDARY LR"x(/>
              </StackPanel>
              <ToggleSwitch x:Name="LoopSw" Grid.Column="2" VerticalAlignment="Center" OnContent="" OffContent="" MinWidth="0" Margin="0,0,-8,0"/>
            </Grid>
          </Border>

          <Border)x" CARD LR"x( Padding="16,14">
            <StackPanel Spacing="8">
              <Grid ColumnSpacing="16">
                <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/></Grid.ColumnDefinitions>
                <FontIcon Glyph="&#xE8B7;" FontSize="20" VerticalAlignment="Center"/>
                <StackPanel Grid.Column="1">
                  <TextBlock Text="Tiến trình con"/>
                  <TextBlock Text="Những chương trình do ứng dụng này khởi chạy." Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="Wrap")x" SECONDARY LR"x(/>
                </StackPanel>
              </Grid>
              <RadioButtons x:Name="ChildBox" Margin="36,0,0,0">
                <x:String>Chặn exe con nằm trong thư mục ứng dụng</x:String>
                <x:String>Chặn mọi tiến trình con</x:String>
                <x:String>Không chặn tiến trình con</x:String>
              </RadioButtons>
              <InfoBar x:Name="AllWarn" Severity="Warning" IsClosable="False"
                       Message="Luật gắn theo file exe. Chương trình dùng chung mà ứng dụng gọi (trình duyệt, cmd.exe, msedgewebview2.exe…) sẽ mất mạng ở mọi nơi. Bỏ tích exe đó bên dưới để loại trừ."/>
            </StackPanel>
          </Border>

          <Border x:Name="KidsCard")x" CARD LR"x( Padding="16,14">
            <StackPanel Spacing="4">
              <TextBlock Text="Exe con đã phát hiện"/>
              <TextBlock x:Name="KidsHint" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="Wrap")x" SECONDARY LR"x(/>
              <StackPanel x:Name="Kids" Margin="0,4,0,0"/>
            </StackPanel>
          </Border>

          <Button x:Name="RemoveBtn" Margin="0,8,0,16">
            <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE74D;" FontSize="16"/><TextBlock Text="Bỏ chặn ứng dụng này"/></StackPanel>
            <Button.Flyout>
              <Flyout x:Name="RemoveFlyout">
                <StackPanel Spacing="12" MaxWidth="280">
                  <TextBlock x:Name="RemoveText" TextWrapping="Wrap"/>
                  <Button x:Name="ConfirmRemoveBtn" Content="Bỏ chặn và xoá luật" Style="{StaticResource AccentButtonStyle}"/>
                </StackPanel>
              </Flyout>
            </Button.Flyout>
          </Button>
        </StackPanel>
      </ScrollViewer>
    </Grid>
  </Grid>

  <Grid Grid.Row="4" Padding="28,8,28,12" ColumnSpacing="24">
    <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/><ColumnDefinition Width="Auto"/></Grid.ColumnDefinitions>
    <ToggleSwitch x:Name="PersistSw" OnContent="Giữ chặn sau khi thoát / khởi động lại" OffContent="Giữ chặn sau khi thoát / khởi động lại"
                  ToolTipService.ToolTip="Bật: luật chặn vẫn có hiệu lực khi AppNetBlocker không chạy, kể cả sau khi khởi động lại máy. Tắt: thoát ứng dụng là hết chặn."/>
    <ToggleSwitch x:Name="AutoSw" Grid.Column="1" OnContent="Chạy cùng Windows" OffContent="Chạy cùng Windows"
                  ToolTipService.ToolTip="Tự chạy ẩn ở khay hệ thống khi đăng nhập, để tiếp tục phát hiện tiến trình con mới."/>
    <Button x:Name="ExitBtn" Grid.Column="3" VerticalAlignment="Center"
            ToolTipService.ToolTip="Tắt hẳn AppNetBlocker. Nút X của cửa sổ chỉ thu ứng dụng về khay hệ thống.">
      <StackPanel Orientation="Horizontal" Spacing="8"><FontIcon Glyph="&#xE7E8;" FontSize="16"/><TextBlock Text="Thoát"/></StackPanel>
    </Button>
  </Grid>
</Grid>)x";

static const wchar_t ROW_XAML[] =
LR"x(<Grid)x" XMLNS LR"x( ColumnSpacing="12" Padding="0,8">
  <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/><ColumnDefinition Width="Auto"/><ColumnDefinition Width="Auto"/></Grid.ColumnDefinitions>
  <Image x:Name="Icon" Width="32" Height="32" VerticalAlignment="Center"/>
  <StackPanel Grid.Column="1" VerticalAlignment="Center">
    <TextBlock x:Name="Name" Style="{StaticResource BodyStrongTextBlockStyle}" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis"/>
    <TextBlock x:Name="Path" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis")x" SECONDARY LR"x(/>
  </StackPanel>
  <StackPanel Grid.Column="2" VerticalAlignment="Center">
    <TextBlock x:Name="StOn" Text="● Đang chặn" HorizontalAlignment="Right" Foreground="{ThemeResource SystemFillColorSuccessBrush}"/>
    <TextBlock x:Name="StOff" Text="Tắt" HorizontalAlignment="Right" Foreground="{ThemeResource TextFillColorTertiaryBrush}"/>
    <TextBlock x:Name="StErr" Text="Lỗi" HorizontalAlignment="Right" Foreground="{ThemeResource SystemFillColorCriticalBrush}"/>
    <TextBlock x:Name="Info" Style="{StaticResource CaptionTextBlockStyle}" HorizontalAlignment="Right")x" SECONDARY LR"x(/>
  </StackPanel>
  <ToggleSwitch x:Name="Sw" Grid.Column="3" VerticalAlignment="Center" OnContent="" OffContent="" MinWidth="0" Margin="4,0,-8,0"/>
</Grid>)x";

static const wchar_t KID_XAML[] =
LR"x(<CheckBox)x" XMLNS LR"x( HorizontalAlignment="Stretch" HorizontalContentAlignment="Stretch" Padding="8,6,0,6">
  <Grid ColumnSpacing="10">
    <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/></Grid.ColumnDefinitions>
    <Image x:Name="Icon" Width="20" Height="20" VerticalAlignment="Center"/>
    <StackPanel Grid.Column="1">
      <TextBlock x:Name="Name" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis"/>
      <TextBlock x:Name="Path" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis")x" SECONDARY LR"x(/>
    </StackPanel>
  </Grid>
</CheckBox>)x";

static const wchar_t HEADER_XAML[] =
LR"x(<TextBlock)x" XMLNS LR"x( Style="{StaticResource BodyStrongTextBlockStyle}" Margin="0,8,0,4")x" SECONDARY LR"x(/>)x";

static const wchar_t PICKER_XAML[] =
LR"x(<StackPanel)x" XMLNS LR"x( Spacing="12" Width="480">
  <TextBox x:Name="Query" PlaceholderText="Tìm theo tên hoặc đường dẫn"/>
  <ListView x:Name="Procs" Height="360" SelectionMode="Single"/>
</StackPanel>)x";

static const wchar_t PROC_XAML[] =
LR"x(<Grid)x" XMLNS LR"x( ColumnSpacing="12" Padding="0,6">
  <Grid.ColumnDefinitions><ColumnDefinition Width="Auto"/><ColumnDefinition Width="*"/></Grid.ColumnDefinitions>
  <Image x:Name="Icon" Width="24" Height="24" VerticalAlignment="Center"/>
  <StackPanel Grid.Column="1">
    <TextBlock x:Name="Name" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis"/>
    <TextBlock x:Name="Path" Style="{StaticResource CaptionTextBlockStyle}" TextWrapping="NoWrap" TextTrimming="CharacterEllipsis")x" SECONDARY LR"x(/>
  </StackPanel>
</Grid>)x";

// ------------------------------------------------------------ WinUI window

template <class T> static T Find(FrameworkElement const& root, const wchar_t* name) {
    return root.FindName(name).as<T>();
}
static void Show(UIElement const& e, bool visible) {
    e.Visibility(visible ? Visibility::Visible : Visibility::Collapsed);
}

struct RowUi {
    std::wstring path;
    TextBlock name{ nullptr }, sub{ nullptr }, stOn{ nullptr }, stOff{ nullptr }, stErr{ nullptr }, info{ nullptr };
    ToggleSwitch sw{ nullptr };
};

struct Ui {
    Window window{ nullptr };
    HWND hwnd = nullptr;
    bool updating = false;         // true while code (not the user) changes control values
    bool closing = false;
    bool dialogOpen = false;

    ListView list{ nullptr };
    FrameworkElement root{ nullptr }, listCard{ nullptr }, rightPane{ nullptr };
    FrameworkElement empty{ nullptr }, detail{ nullptr }, detailEmpty{ nullptr }, kidsCard{ nullptr };
    InfoBar engineBar{ nullptr }, msgBar{ nullptr }, dErr{ nullptr }, allWarn{ nullptr };
    TextBlock subtitle{ nullptr }, dName{ nullptr }, dPath{ nullptr }, dirHint{ nullptr }, kidsHint{ nullptr }, removeText{ nullptr };
    Button removeBtn{ nullptr }, addBtn{ nullptr }, pickBtn{ nullptr };
    Flyout removeFlyout{ nullptr };
    Image dIcon{ nullptr };
    ComboBox dir{ nullptr };
    RadioButtons child{ nullptr };
    ToggleSwitch loop{ nullptr }, persist{ nullptr }, autostart{ nullptr };
    StackPanel kids{ nullptr };

    std::vector<RowUi> rows;
    std::vector<CheckBox> kidBoxes;
    std::wstring kidsKey;          // which rule + child list the checkboxes were built for
};
static std::unique_ptr<Ui> g_ui;   // null while the app sits in the tray

static void ShowMessage(const std::wstring& text) {
    if (!g_ui) return;
    g_ui->msgBar.Message(text);
    g_ui->msgBar.IsOpen(true);
}

static const wchar_t* DirName(int dir) {
    return dir == DIR_OUT ? L"Outbound" : dir == DIR_IN ? L"Inbound" : L"Cả hai chiều";
}

static void BuildRows() {
    Ui& u = *g_ui;
    u.list.Items().Clear();
    u.rows.clear();
    for (const Rule& r : g_cfg.rules) {
        auto grid = XamlReader::Load(ROW_XAML).as<FrameworkElement>();
        RowUi row;
        row.path = r.path;
        row.name = Find<TextBlock>(grid, L"Name");
        row.sub = Find<TextBlock>(grid, L"Path");
        row.stOn = Find<TextBlock>(grid, L"StOn");
        row.stOff = Find<TextBlock>(grid, L"StOff");
        row.stErr = Find<TextBlock>(grid, L"StErr");
        row.info = Find<TextBlock>(grid, L"Info");
        row.sw = Find<ToggleSwitch>(grid, L"Sw");
        Find<Image>(grid, L"Icon").Source(ExeIcon(r.path));
        row.name.Text(AppTitle(r.path));
        row.sub.Text(r.path);
        ToolTipService::SetToolTip(row.sub, box_value(r.path));
        ToolTipService::SetToolTip(row.sw, box_value(L"Bật / tắt chặn mạng cho ứng dụng này"));
        Automation::AutomationProperties::SetName(row.sw, L"Bật chặn " + FileNameOf(r.path));
        row.sw.Toggled([path = r.path](winrt::Windows::Foundation::IInspectable const& s, RoutedEventArgs const&) {
            if (!g_ui || g_ui->updating) return;
            g_sel = path;
            CmdSet(path, L"enabled", s.as<ToggleSwitch>().IsOn());
        });
        ListViewItem item;
        item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        item.Content(grid);
        Automation::AutomationProperties::SetName(item, FileNameOf(r.path));

        // right-click menu
        MenuFlyout menu;
        MenuFlyoutItem open, remove;
        open.Text(L"Mở vị trí file");
        open.Click([path = r.path](auto&&, auto&&) { OpenFileLocation(path); });
        remove.Text(L"Bỏ chặn và xoá luật");
        remove.Click([path = r.path](auto&&, auto&&) { CmdRemove(path); });
        menu.Items().Append(open);
        menu.Items().Append(MenuFlyoutSeparator());
        menu.Items().Append(remove);
        item.ContextFlyout(menu);

        u.list.Items().Append(item);
        u.rows.push_back(std::move(row));
    }
}

static void RefreshDetail() {
    Ui& u = *g_ui;
    Rule* r = FindRule(g_sel);
    Show(u.detail, r != nullptr);
    Show(u.detailEmpty, r == nullptr);
    if (!r) return;

    u.dName.Text(AppTitle(r->path));
    u.dPath.Text(r->path);
    u.removeText.Text(L"Bỏ chặn " + AppTitle(r->path) + L"? Ứng dụng và các exe con của nó sẽ có mạng trở lại ngay.");
    u.dIcon.Source(ExeIcon(r->path));
    u.dErr.IsOpen(r->enabled && r->lastError != 0);
    if (r->enabled && r->lastError) u.dErr.Message(FriendlyError(r->lastError));

    u.dir.SelectedIndex(r->dir == DIR_BOTH ? 0 : r->dir == DIR_OUT ? 1 : 2);
    u.dirHint.Text(r->dir == DIR_BOTH ? L"Chặn cả kết nối đi ra lẫn đi vào."
                 : r->dir == DIR_OUT ? L"Ứng dụng không thể kết nối ra ngoài."
                                     : L"Bên ngoài không thể kết nối vào ứng dụng.");
    u.loop.IsOn(r->allowLoopback);
    u.child.SelectedIndex(r->childMode == CHILD_SAME_FOLDER ? 0 : r->childMode == CHILD_ALL ? 1 : 2);
    u.allWarn.IsOpen(r->childMode == CHILD_ALL);

    Show(u.kidsCard, r->childMode != CHILD_NONE);
    std::wstring key = r->path;
    for (const ChildExe& c : r->children) key += L"|" + c.path;
    if (key != u.kidsKey) {                    // rebuild only when the list itself changed
        u.kidsKey = key;
        u.kids.Children().Clear();
        u.kidBoxes.clear();
        for (const ChildExe& c : r->children) {
            auto cb = XamlReader::Load(KID_XAML).as<CheckBox>();
            Find<Image>(cb, L"Icon").Source(ExeIcon(c.path));
            Find<TextBlock>(cb, L"Name").Text(AppTitle(c.path));
            Find<TextBlock>(cb, L"Path").Text(c.path);
            ToolTipService::SetToolTip(cb, box_value(c.path));
            Automation::AutomationProperties::SetName(cb, FileNameOf(c.path));
            cb.Click([kid = c.path](winrt::Windows::Foundation::IInspectable const& s, RoutedEventArgs const&) {
                if (!g_ui || g_ui->updating) return;
                auto checked = s.as<CheckBox>().IsChecked();
                CmdKid(g_sel, kid, checked && checked.Value());
            });
            u.kids.Children().Append(cb);
            u.kidBoxes.push_back(cb);
        }
    }
    for (size_t i = 0; i < u.kidBoxes.size() && i < r->children.size(); i++)
        u.kidBoxes[i].IsChecked(!r->children[i].excluded);
    u.kidsHint.Text(r->children.empty()
        ? L"Chưa phát hiện exe con nào. Danh sách tự cập nhật khi ứng dụng khởi chạy tiến trình con."
        : L"Các chương trình ứng dụng này đã khởi chạy. Bỏ tích để không chặn chương trình đó.");
}

// Brings every control in line with g_cfg.
static void Refresh() {
    if (!g_ui) return;
    Ui& u = *g_ui;
    u.updating = true;

    if (!FindRule(g_sel)) g_sel = g_cfg.rules.empty() ? std::wstring() : g_cfg.rules[0].path;

    bool same = u.rows.size() == g_cfg.rules.size();
    for (size_t i = 0; same && i < u.rows.size(); i++) same = IEq(u.rows[i].path, g_cfg.rules[i].path);
    if (!same) BuildRows();

    int blocking = 0, selIndex = -1;
    for (size_t i = 0; i < g_cfg.rules.size(); i++) {
        const Rule& r = g_cfg.rules[i];
        RowUi& row = u.rows[i];
        const bool error = r.enabled && r.lastError != 0, on = r.enabled && !error;
        if (on) blocking++;
        if (IEq(r.path, g_sel)) selIndex = (int)i;
        int kids = 0;
        for (const ChildExe& c : r.children) if (!c.excluded && ChildQualifies(r, c.path)) kids++;
        std::wstring info = DirName(r.dir);
        if (kids > 0) info += L" · " + std::to_wstring(kids) + L" exe con";
        row.info.Text(info);
        Show(row.stOn, on);
        Show(row.stOff, !r.enabled);
        Show(row.stErr, error);
        row.sw.IsOn(r.enabled);
    }
    if (u.list.SelectedIndex() != selIndex) u.list.SelectedIndex(selIndex);
    // with nothing blocked yet, the call to action takes the whole width
    const bool none = g_cfg.rules.empty();
    Show(u.empty, none);
    Show(u.list, !none);
    Show(u.rightPane, !none);
    Show(u.addBtn, !none);
    Show(u.pickBtn, !none);
    Grid::SetColumnSpan(u.listCard, none ? 2 : 1);

    u.subtitle.Text(g_cfg.rules.empty() ? L"Cắt mạng của một ứng dụng và các tiến trình con của nó"
        : L"Đang chặn " + std::to_wstring(blocking) + L" / " + std::to_wstring(g_cfg.rules.size()) + L" ứng dụng");
    u.engineBar.IsOpen(g_engineError != 0);
    if (g_engineError) u.engineBar.Message(FriendlyError(g_engineError));
    u.persist.IsOn(g_cfg.persist);
    u.autostart.IsOn(g_autostart);
    RefreshDetail();

    u.updating = false;
}

static std::wstring BrowseExe() {
    wchar_t file[32768] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_ui ? g_ui->hwnd : nullptr;
    ofn.lpstrFilter = L"Chương trình (*.exe)\0*.exe\0Tất cả file (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = ARRAYSIZE(file);
    ofn.lpstrTitle = L"Chọn ứng dụng cần chặn mạng";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    return GetOpenFileNameW(&ofn) ? std::wstring(file) : std::wstring();
}

// "Pick a running process" dialog.
static void ShowPicker() {
    if (!g_ui || g_ui->dialogOpen) return;

    // Processes that own a visible window are what people think of as "apps":
    // they are listed first, background processes after them.
    struct Entry { std::wstring path, title; bool app; };
    auto entries = std::make_shared<std::vector<Entry>>();
    std::vector<DWORD> windowPids;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (IsWindowVisible(h) && GetWindowTextLengthW(h) > 0 && !(GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            ((std::vector<DWORD>*)lp)->push_back(pid);
        }
        return TRUE;
    }, (LPARAM)&windowPids);

    std::vector<ProcInfo> procs;
    SnapshotProcesses(procs);
    for (const ProcInfo& p : procs) {
        if (p.path.empty() || IEq(p.path, g_selfPath) || FindRule(p.path)) continue;   // already blocked: not offered again
        const bool app = std::find(windowPids.begin(), windowPids.end(), p.pid) != windowPids.end();
        bool dup = false;
        for (Entry& e : *entries) if (IEq(e.path, p.path)) { e.app |= app; dup = true; break; }
        if (!dup) entries->push_back({ p.path, AppTitle(p.path), app });
    }
    std::sort(entries->begin(), entries->end(), [](const Entry& a, const Entry& b) {
        if (a.app != b.app) return a.app;
        return _wcsicmp(a.title.c_str(), b.title.c_str()) < 0;
    });

    auto content = XamlReader::Load(PICKER_XAML).as<FrameworkElement>();
    auto query = Find<TextBox>(content, L"Query");
    auto list = Find<ListView>(content, L"Procs");
    auto shown = std::make_shared<std::vector<std::wstring>>();   // one per list item; empty for a group header

    auto fill = [entries, shown, list, query]() {
        std::wstring q(query.Text());
        CharLowerBuffW(q.data(), (DWORD)q.size());
        list.Items().Clear();
        shown->clear();
        int group = -1, first = -1;
        for (const Entry& e : *entries) {
            std::wstring low = e.title + L"\n" + e.path;
            CharLowerBuffW(low.data(), (DWORD)low.size());
            if (!q.empty() && low.find(q) == std::wstring::npos) continue;
            if (group != (e.app ? 1 : 0)) {
                group = e.app ? 1 : 0;
                auto text = XamlReader::Load(HEADER_XAML).as<TextBlock>();
                text.Text(e.app ? L"Ứng dụng đang mở" : L"Tiến trình chạy nền");
                ListViewItem header;
                header.Content(text);
                header.IsEnabled(false);
                header.MinHeight(0);
                list.Items().Append(header);
                shown->push_back(std::wstring());
            }
            auto row = XamlReader::Load(PROC_XAML).as<FrameworkElement>();
            Find<Image>(row, L"Icon").Source(ExeIcon(e.path));
            Find<TextBlock>(row, L"Name").Text(e.title);
            Find<TextBlock>(row, L"Path").Text(e.path);
            ListViewItem item;
            item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            item.Content(row);
            Automation::AutomationProperties::SetName(item, FileNameOf(e.path));
            list.Items().Append(item);
            if (first < 0) first = (int)shown->size();
            shown->push_back(e.path);
        }
        if (first >= 0) list.SelectedIndex(first);
        if (list.Items().Size() > 0) list.ScrollIntoView(list.Items().GetAt(0));
    };
    fill();

    ContentDialog dlg;
    dlg.XamlRoot(g_ui->window.Content().XamlRoot());
    dlg.Title(box_value(L"Chọn ứng dụng đang chạy"));
    dlg.Content(content);
    dlg.PrimaryButtonText(L"Chặn ứng dụng");
    dlg.CloseButtonText(L"Huỷ");
    dlg.DefaultButton(ContentDialogButton::Primary);

    auto accept = [shown, list]() {
        int i = list.SelectedIndex();
        if (i >= 0 && i < (int)shown->size() && !(*shown)[i].empty()) CmdAdd((*shown)[i]);
    };
    auto canAccept = [shown, list, dlg]() {
        int i = list.SelectedIndex();
        dlg.IsPrimaryButtonEnabled(i >= 0 && i < (int)shown->size() && !(*shown)[i].empty());
    };
    canAccept();
    list.SelectionChanged([canAccept](auto&&, auto&&) { canAccept(); });
    query.TextChanged([fill, canAccept](auto&&, auto&&) { fill(); canAccept(); });
    dlg.Opened([query, list](auto&&, auto&&) {
        if (list.Items().Size() > 0) list.ScrollIntoView(list.Items().GetAt(0));
        query.Focus(FocusState::Programmatic);
    });
    dlg.PrimaryButtonClick([accept](auto&&, auto&&) { accept(); });
    list.DoubleTapped([accept, dlg](auto&&, auto&&) { dlg.Hide(); accept(); });
    dlg.Closed([](auto&&, auto&&) { if (g_ui) g_ui->dialogOpen = false; });

    g_ui->dialogOpen = true;
    dlg.ShowAsync();
}

static void CreateUi() {
    g_ui = std::make_unique<Ui>();
    Ui& u = *g_ui;
    u.window = Window();
    u.window.Title(APP_NAME);
    u.window.SystemBackdrop(Media::MicaBackdrop());

    auto root = XamlReader::Load(ROOT_XAML).as<FrameworkElement>();
    u.list = Find<ListView>(root, L"RuleList");
    u.empty = Find<FrameworkElement>(root, L"Empty");
    u.detail = Find<FrameworkElement>(root, L"Detail");
    u.detailEmpty = Find<FrameworkElement>(root, L"DetailEmpty");
    u.kidsCard = Find<FrameworkElement>(root, L"KidsCard");
    u.engineBar = Find<InfoBar>(root, L"EngineBar");
    u.msgBar = Find<InfoBar>(root, L"MsgBar");
    u.dErr = Find<InfoBar>(root, L"DErr");
    u.allWarn = Find<InfoBar>(root, L"AllWarn");
    u.subtitle = Find<TextBlock>(root, L"Subtitle");
    u.dName = Find<TextBlock>(root, L"DName");
    u.dPath = Find<TextBlock>(root, L"DPath");
    u.dirHint = Find<TextBlock>(root, L"DirHint");
    u.kidsHint = Find<TextBlock>(root, L"KidsHint");
    u.dIcon = Find<Image>(root, L"DIcon");
    u.dir = Find<ComboBox>(root, L"DirBox");
    u.child = Find<RadioButtons>(root, L"ChildBox");
    u.loop = Find<ToggleSwitch>(root, L"LoopSw");
    u.persist = Find<ToggleSwitch>(root, L"PersistSw");
    u.autostart = Find<ToggleSwitch>(root, L"AutoSw");
    u.kids = Find<StackPanel>(root, L"Kids");
    Find<Image>(root, L"TitleIcon").Source(IconToImage(g_iconSmall, GetSystemMetrics(SM_CXSMICON)));
    Automation::AutomationProperties::SetName(u.loop, L"Cho phép kết nối nội bộ (localhost)");
    Automation::AutomationProperties::SetName(u.dir, L"Hướng chặn");

    u.root = root;
    u.listCard = Find<FrameworkElement>(root, L"ListCard");
    u.rightPane = Find<FrameworkElement>(root, L"RightPane");
    u.removeBtn = Find<Button>(root, L"RemoveBtn");
    u.removeFlyout = Find<Flyout>(root, L"RemoveFlyout");
    u.removeText = Find<TextBlock>(root, L"RemoveText");

    u.addBtn = Find<Button>(root, L"AddBtn");
    u.pickBtn = Find<Button>(root, L"PickBtn");
    u.addBtn.Click([](auto&&, auto&&) { CmdAdd(BrowseExe()); });
    u.pickBtn.Click([](auto&&, auto&&) { ShowPicker(); });
    Find<Button>(root, L"EmptyAddBtn").Click([](auto&&, auto&&) { CmdAdd(BrowseExe()); });
    Find<Button>(root, L"EmptyPickBtn").Click([](auto&&, auto&&) { ShowPicker(); });
    Find<Button>(root, L"ExitBtn").Click([](auto&&, auto&&) { DoExit(); });
    Find<HyperlinkButton>(root, L"OpenFolderBtn").Click([](auto&&, auto&&) { OpenFileLocation(g_sel); });
    // the remove button only opens its confirmation flyout; this one removes
    Find<Button>(root, L"ConfirmRemoveBtn").Click([](auto&&, auto&&) {
        if (!g_ui) return;
        g_ui->removeFlyout.Hide();
        CmdRemove(g_sel);
    });
    u.list.KeyDown([](auto&&, Input::KeyRoutedEventArgs const& e) {
        if (!g_ui || e.Key() != winrt::Windows::System::VirtualKey::Delete || !FindRule(g_sel)) return;
        g_ui->removeFlyout.ShowAt(g_ui->removeBtn);
        e.Handled(true);
    });

    u.list.SelectionChanged([](auto&&, auto&&) {
        if (!g_ui || g_ui->updating) return;
        int i = g_ui->list.SelectedIndex();
        if (i < 0 || i >= (int)g_ui->rows.size()) return;
        g_sel = g_ui->rows[i].path;
        Refresh();
    });
    u.dir.SelectionChanged([](auto&&, auto&&) {
        if (!g_ui || g_ui->updating) return;
        static const int map[] = { DIR_BOTH, DIR_OUT, DIR_IN };
        int i = g_ui->dir.SelectedIndex();
        if (i >= 0 && i < 3) CmdSet(g_sel, L"dir", map[i]);
    });
    u.child.SelectionChanged([](auto&&, auto&&) {
        if (!g_ui || g_ui->updating) return;
        static const int map[] = { CHILD_SAME_FOLDER, CHILD_ALL, CHILD_NONE };
        int i = g_ui->child.SelectedIndex();
        if (i >= 0 && i < 3) CmdSet(g_sel, L"children", map[i]);
    });
    u.loop.Toggled([](auto&&, auto&&) {
        if (g_ui && !g_ui->updating) CmdSet(g_sel, L"loopback", g_ui->loop.IsOn());
    });
    u.persist.Toggled([](auto&&, auto&&) {
        if (g_ui && !g_ui->updating) CmdPersist(g_ui->persist.IsOn());
    });
    u.autostart.Toggled([](auto&&, auto&&) {
        if (g_ui && !g_ui->updating) CmdAutostart(g_ui->autostart.IsOn());
    });

    u.window.Content(root);
    u.window.ExtendsContentIntoTitleBar(true);
    u.window.SetTitleBar(Find<UIElement>(root, L"TitleBar"));

    u.window.as<::IWindowNative>()->get_WindowHandle(&u.hwnd);
    auto appWindow = u.window.AppWindow();
    appWindow.TitleBar().PreferredHeightOption(Windowing::TitleBarHeightOption::Tall);
    // HICON -> IconId, the way Microsoft.UI.Interop.h does it (the function is
    // exported by the framework package, which is loaded by now)
    if (HMODULE udk = GetModuleHandleW(L"Microsoft.Internal.FrameworkUdk.dll")) {
        typedef HRESULT(STDAPICALLTYPE * GetIconIdFn)(HICON, winrt::Microsoft::UI::IconId*);
        winrt::Microsoft::UI::IconId id{};
        if (auto fn = (GetIconIdFn)GetProcAddress(udk, "Windowing_GetIconIdFromIcon"); fn && SUCCEEDED(fn(g_icon, &id)))
            appWindow.SetIcon(id);
    }

    const UINT dpi = GetDpiForWindow(u.hwnd);
    RECT work{ 0, 0, 1920, 1080 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int w = std::min<int>(MulDiv(1180, dpi, 96), work.right - work.left - 40);
    const int h = std::min<int>(MulDiv(800, dpi, 96), work.bottom - work.top - 40);
    appWindow.MoveAndResize({ work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2, w, h });
    if (auto presenter = appWindow.Presenter().try_as<Windowing::OverlappedPresenter>()) {
        presenter.PreferredMinimumWidth(MulDiv(980, dpi, 96));
        presenter.PreferredMinimumHeight(MulDiv(600, dpi, 96));
    }
    // The X button sends the app to the tray; the window itself is destroyed
    // there (from the controller window, not from inside this event).
    appWindow.Closing([](auto&&, Windowing::AppWindowClosingEventArgs const& args) {
        if (g_ui && g_ui->closing) return;
        args.Cancel(true);
        PostMessageW(g_ctl, WM_HIDEUI, 0, 0);
    });

    Refresh();
    u.window.Activate();
}

static void DestroyUi() {
    if (!g_ui) return;
    g_ui->closing = true;
    Window w = g_ui->window;
    g_ui.reset();
    w.Close();
}

// ------------------------------------------------------------ tray + controller window

static void TrayAdd() {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = g_ctl;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = g_iconSmall;
    wcscpy_s(n.szTip, L"AppNetBlocker - chặn mạng theo ứng dụng");
    Shell_NotifyIconW(NIM_ADD, &n);
}
static void TrayRemove() {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = g_ctl;
    n.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &n);
}
static void TrayBalloon(const wchar_t* text) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = g_ctl;
    n.uID = 1;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_INFO;
    wcscpy_s(n.szInfoTitle, APP_NAME);
    wcscpy_s(n.szInfo, text);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void ShowMain() {
    if (!g_ui) { CreateUi(); return; }
    if (IsIconic(g_ui->hwnd)) ShowWindow(g_ui->hwnd, SW_RESTORE);
    g_ui->window.Activate();
    SetForegroundWindow(g_ui->hwnd);
}
static void HideToTray() {
    DestroyUi();
    if (!g_trayNoticeShown) {
        g_trayNoticeShown = true;
        TrayBalloon(L"Vẫn đang chạy ở khay hệ thống để theo dõi tiến trình con. Chuột phải vào biểu tượng để thoát.");
    }
}
static void DoExit() {
    KillTimer(g_ctl, TIMER_SCAN);
    EtwStop();
    if (!g_cfg.persist) WfpDeleteAllOurs();
    Save();
    DestroyUi();
    TrayRemove();
    DestroyWindow(g_ctl);
    g_ctl = nullptr;
    Application::Current().Exit();
}

// A command from a test script: {"cmd":"set","path":"...","key":"dir","value":1} etc.
static void HandleTestCommand(const std::wstring& json) {
    auto m = ParseFlat(json);
    const std::wstring cmd = m[L"cmd"];
    const int value = _wtoi(m[L"value"].c_str());
    if (cmd == L"add") CmdAdd(m[L"path"]);
    else if (cmd == L"remove") CmdRemove(m[L"path"]);
    else if (cmd == L"set") CmdSet(m[L"path"], m[L"key"], value);
    else if (cmd == L"kid") CmdKid(m[L"path"], m[L"kid"], value != 0);
    else if (cmd == L"persist") CmdPersist(value != 0);
    else if (cmd == L"autostart") CmdAutostart(value != 0);
    else if (cmd == L"show") ShowMain();
    else if (cmd == L"hide") HideToTray();
    else if (cmd == L"theme") {          // 0 = follow Windows, 1 = light, 2 = dark (to check both looks)
        if (g_ui) g_ui->root.RequestedTheme(value == 2 ? ElementTheme::Dark : value == 1 ? ElementTheme::Light : ElementTheme::Default);
    }
    else if (cmd == L"exit") DoExit();
}

static LRESULT CALLBACK CtlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && g_taskbarCreated) { TrayAdd(); return 0; }
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_SCAN) Scan(true);
        return 0;
    case WM_ETW:
        Scan(false);
        return 0;
    case WM_HIDEUI:
        HideToTray();
        return 0;
    case WM_SHOWME:
        ShowMain();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDM_SHOW) ShowMain();
        else if (LOWORD(wp) == IDM_EXIT) DoExit();
        return 0;
    case WM_COPYDATA: {
        // Test hook. Windows (UIPI) only delivers this from processes that are
        // elevated like we are, so it grants nothing an admin does not have.
        const COPYDATASTRUCT* cd = (const COPYDATASTRUCT*)lp;
        if (!cd || cd->dwData != COPYDATA_CMD || cd->cbData < sizeof(wchar_t)) return FALSE;
        HandleTestCommand(std::wstring((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t)));
        return TRUE;
    }
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) {
            ShowMain();
        } else if (lp == WM_RBUTTONUP) {
            POINT pt;
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, IDM_SHOW, L"Mở AppNetBlocker");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Thoát");
            SetForegroundWindow(hwnd);
            TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
        }
        return 0;
    case WM_ENDSESSION:
        if (wp) { EtwStop(); Save(); }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------ application

struct App : ApplicationT<App, Markup::IXamlMetadataProvider> {
    XamlTypeInfo::XamlControlsXamlMetaDataProvider provider;

    void OnLaunched(LaunchActivatedEventArgs const&) {
        Resources().MergedDictionaries().Append(XamlControlsResources());
        // closing the window to the tray must not end the application
        DispatcherShutdownMode(DispatcherShutdownMode::OnExplicitShutdown);
        UnhandledException([](auto&&, UnhandledExceptionEventArgs const& e) {
            MessageBoxW(nullptr, (L"Lỗi giao diện:\n" + std::wstring(e.Message())).c_str(), APP_NAME, MB_ICONERROR);
        });

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = g_inst;
        wc.lpfnWndProc = CtlProc;
        wc.lpszClassName = CTL_CLASS;
        RegisterClassExW(&wc);
        g_ctl = CreateWindowExW(0, CTL_CLASS, APP_NAME, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g_inst, nullptr);
        TrayAdd();

        g_engineError = WfpOpen();
        if (g_engineError == ERROR_SUCCESS) {
            WfpDeleteAllOurs();    // start from a clean slate, then rebuild from the config
            ReapplyAll();
        } else {
            for (Rule& r : g_cfg.rules) r.lastError = g_engineError;
        }
        g_autostart = AutostartExists();

        EtwStart(g_ctl, WM_ETW);
        SetTimer(g_ctl, TIMER_SCAN, 300, nullptr);
        Scan(true);

        if (!g_startHidden) {
            try { CreateUi(); }
            catch (hresult_error const& e) {
                MessageBoxW(nullptr, (L"Không tạo được giao diện:\n" + std::wstring(e.message())).c_str(), APP_NAME, MB_ICONERROR);
            }
        }
    }
    Markup::IXamlType GetXamlType(winrt::Windows::UI::Xaml::Interop::TypeName const& type) { return provider.GetXamlType(type); }
    Markup::IXamlType GetXamlType(hstring const& name) { return provider.GetXamlType(name); }
    com_array<Markup::XmlnsDefinition> GetXmlnsDefinitions() { return provider.GetXmlnsDefinitions(); }
};

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = inst;
    wchar_t self[32768];
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    g_selfPath = self;

    bool cleanup = false, quiet = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        if (!_wcsicmp(argv[i], L"--tray")) g_startHidden = true;
        else if (!_wcsicmp(argv[i], L"--cleanup")) cleanup = true;
        else if (!_wcsicmp(argv[i], L"--quiet")) quiet = true;
        else if (!_wcsicmp(argv[i], L"--demo")) WfpSetDemo(true);     // interface only, for screenshots and UI work
        else if (!_wcsicmp(argv[i], L"--config") && i + 1 < argc) g_cfgPath = argv[++i];
    }
    if (argv) LocalFree(argv);

    if (cleanup) {             // remove every trace from the system: filters, provider, logon task
        DWORD e = WfpOpen();
        if (e == ERROR_SUCCESS) { WfpRemoveEverything(); WfpClose(); }
        AutostartSet(false);
        if (!quiet)
            MessageBoxW(nullptr, e == ERROR_SUCCESS ? L"Đã gỡ toàn bộ luật chặn của AppNetBlocker."
                                                    : (L"Không mở được Windows Filtering Platform:\n" + ErrorText(e)).c_str(),
                        APP_NAME, e == ERROR_SUCCESS ? MB_ICONINFORMATION : MB_ICONERROR);
        return e == ERROR_SUCCESS ? 0 : 1;
    }

    // A custom --config (tests, development) runs next to the normal instance.
    HANDLE mutex = nullptr;
    if (g_cfgPath.empty()) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\AppNetBlocker_SingleInstance");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND other = FindWindowW(CTL_CLASS, nullptr)) PostMessageW(other, WM_SHOWME, 0, 0);
            return 0;
        }
        g_cfgPath = DefaultConfigPath();
    }

    g_icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    g_iconSmall = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    LoadConfig(g_cfgPath, g_cfg);
    EnableDebugPrivilege();

    init_apartment(apartment_type::single_threaded);
    // WinUI lives in the Windows App Runtime 1.7 framework package; this
    // locates it (and offers to install it when it is missing).
    HRESULT hr = MddBootstrapInitialize2(0x00010007, L"", PACKAGE_VERSION{},
                                         MddBootstrapInitializeOptions_OnNoMatch_ShowUI);
    if (FAILED(hr)) {
        if (!g_startHidden)
            MessageBoxW(nullptr, L"Cần cài Windows App Runtime 1.7 để hiển thị giao diện.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    Application::Start([](auto&&) { make<App>(); });
    MddBootstrapShutdown();

    WfpClose();
    if (mutex) CloseHandle(mutex);
    return 0;
}
