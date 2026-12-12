#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#include <vector>

// ---------------------------------------------------------------- model

enum Dir { DIR_OUT = 1, DIR_IN = 2, DIR_BOTH = 3 };
enum ChildMode { CHILD_NONE = 0, CHILD_SAME_FOLDER = 1, CHILD_ALL = 2 };

struct ChildExe {
    std::wstring path;
    bool excluded = false;   // user chose not to block this one
};

struct Rule {
    std::wstring path;                 // root executable (Win32 path)
    int dir = DIR_BOTH;
    int childMode = CHILD_SAME_FOLDER;
    bool allowLoopback = true;
    bool enabled = true;
    std::vector<ChildExe> children;    // executables learned from the process tree

    // runtime only
    std::vector<UINT64> filterIds;
    DWORD lastError = 0;
    int missing = 0;                   // child executables that could not be blocked
};

struct Config {
    bool persist = true;               // keep filters after exit / reboot
    std::vector<Rule> rules;
};

// ---------------------------------------------------------------- helpers

inline bool IEq(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}
inline std::wstring FileNameOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}
inline std::wstring DirOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? std::wstring() : p.substr(0, i);
}
// Should a descendant executable be blocked under this rule's child mode?
inline bool ChildQualifies(const Rule& r, const std::wstring& child) {
    if (r.childMode == CHILD_ALL) return true;
    if (r.childMode == CHILD_NONE) return false;
    std::wstring d = DirOf(r.path) + L"\\";
    return child.size() > d.size() && _wcsnicmp(child.c_str(), d.c_str(), d.size()) == 0;
}

// ---------------------------------------------------------------- wfp.cpp

void  WfpSetDemo(bool on);                     // demo mode: rules look applied, the firewall is never touched
DWORD WfpOpen();                               // open engine, register provider + sublayer
void  WfpClose();
void  WfpDeleteAllOurs();                      // remove every filter owned by this app
void  WfpRemoveEverything();                   // filters + sublayer + provider
void  ApplyRule(Rule& r, bool persist);        // (re)create the filters of one rule
std::wstring ErrorText(DWORD err);

// ---------------------------------------------------------------- tracker.cpp

struct ProcInfo {
    DWORD pid = 0, ppid = 0;
    ULONGLONG ctime = 0;                       // creation time (FILETIME), 0 if unknown
    std::wstring path;                         // empty if it could not be queried
    std::wstring exeName;
};

void EnableDebugPrivilege();
void SnapshotProcesses(std::vector<ProcInfo>& out);
bool EtwStart(HWND notify, UINT msg);          // real-time process-start events
void EtwStop();
// Finds executables started by blocked applications. Returns true when a rule
// gained a child; the indexes of those rules are appended to `dirty`.
bool TrackerScan(Config& cfg, const std::wstring& selfPath, std::vector<size_t>& dirty, bool poll);

// ---------------------------------------------------------------- config.cpp

std::wstring DefaultConfigPath();
bool LoadConfig(const std::wstring& file, Config& cfg);
bool SaveConfig(const std::wstring& file, const Config& cfg);
