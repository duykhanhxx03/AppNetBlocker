// Plain UTF-8 text config:
//   persist=1
//   [rule]
//   path=C:\...\app.exe
//   dir=3  children=1  loopback=1  enabled=1
//   child=C:\...\helper.exe      (blocked child)
//   xchild=C:\...\other.exe      (child the user excluded)
#include "common.h"

std::wstring DefaultConfigPath() {
    wchar_t pd[MAX_PATH] = L"C:\\ProgramData";
    GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
    std::wstring dir = std::wstring(pd) + L"\\AppNetBlocker";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

bool LoadConfig(const std::wstring& file, Config& cfg) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(h, nullptr), got = 0;
    std::string raw(size, '\0');
    bool ok = size == 0 || ReadFile(h, raw.data(), size, &got, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    raw.resize(got);
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF)
        raw.erase(0, 3);

    int wn = MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)raw.size(), nullptr, 0);
    std::wstring text(wn, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)raw.size(), text.data(), wn);

    cfg = Config();
    Rule* cur = nullptr;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.empty()) continue;
        if (line == L"[rule]") { cfg.rules.emplace_back(); cur = &cfg.rules.back(); continue; }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring key = line.substr(0, eq), val = line.substr(eq + 1);
        int num = _wtoi(val.c_str());
        if (!cur) {
            if (key == L"persist") cfg.persist = num != 0;
            continue;
        }
        if (key == L"path") cur->path = val;
        else if (key == L"dir") cur->dir = (num >= DIR_OUT && num <= DIR_BOTH) ? num : DIR_BOTH;
        else if (key == L"children") cur->childMode = (num >= CHILD_NONE && num <= CHILD_ALL) ? num : CHILD_SAME_FOLDER;
        else if (key == L"loopback") cur->allowLoopback = num != 0;
        else if (key == L"enabled") cur->enabled = num != 0;
        else if (key == L"child" && !val.empty()) cur->children.push_back({ val, false });
        else if (key == L"xchild" && !val.empty()) cur->children.push_back({ val, true });
    }
    for (size_t i = cfg.rules.size(); i-- > 0;)
        if (cfg.rules[i].path.empty()) cfg.rules.erase(cfg.rules.begin() + i);
    return true;
}

bool SaveConfig(const std::wstring& file, const Config& cfg) {
    std::wstring t = L"persist=" + std::to_wstring(cfg.persist ? 1 : 0) + L"\r\n";
    for (const Rule& r : cfg.rules) {
        t += L"[rule]\r\npath=" + r.path + L"\r\n";
        t += L"dir=" + std::to_wstring(r.dir) + L"\r\n";
        t += L"children=" + std::to_wstring(r.childMode) + L"\r\n";
        t += L"loopback=" + std::to_wstring(r.allowLoopback ? 1 : 0) + L"\r\n";
        t += L"enabled=" + std::to_wstring(r.enabled ? 1 : 0) + L"\r\n";
        for (const ChildExe& c : r.children) t += (c.excluded ? L"xchild=" : L"child=") + c.path + L"\r\n";
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, t.data(), (int)t.size(), nullptr, 0, nullptr, nullptr);
    std::string raw(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, t.data(), (int)t.size(), raw.data(), n, nullptr, nullptr);

    std::wstring tmp = file + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(h, raw.data(), (DWORD)raw.size(), &wrote, nullptr) && wrote == raw.size();
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
