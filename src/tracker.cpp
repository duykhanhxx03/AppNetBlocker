// Finds the executables that blocked applications start (child processes).
//
// Two sources feed the same "tainted process" table:
//   * ETW (Microsoft-Windows-Kernel-Process): every process start, including
//     processes that live only a few milliseconds.
//   * A periodic process-tree snapshot: covers processes that were already
//     running and works even if the ETW session could not be started.
#include "common.h"
#include <tlhelp32.h>
#include <evntrace.h>
#include <evntcons.h>
#include <tdh.h>
#include <map>
#include <mutex>
#include <atomic>

#ifndef EVENT_TRACE_USE_MS_FLUSH_TIMER
#define EVENT_TRACE_USE_MS_FLUSH_TIMER 0x00000010
#endif

static const ULONGLONG FT_SECOND = 10000000ULL;

static ULONGLONG NowFileTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void EnableDebugPrivilege() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &tok)) return;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &tp.Privileges[0].Luid))
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(tok);
}

// ------------------------------------------------------------ snapshot

static std::map<DWORD, ProcInfo> g_cache;

void SnapshotProcesses(std::vector<ProcInfo>& out) {
    out.clear();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    static std::vector<wchar_t> buf(32768);
    std::map<DWORD, ProcInfo> next;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        DWORD pid = pe.th32ProcessID;
        if (pid == 0 || pid == 4) continue;
        auto it = g_cache.find(pid);
        if (it != g_cache.end() && it->second.ppid == pe.th32ParentProcessID && it->second.exeName == pe.szExeFile) {
            next.emplace(pid, std::move(it->second));
            continue;
        }
        ProcInfo pi;
        pi.pid = pid;
        pi.ppid = pe.th32ParentProcessID;
        pi.exeName = pe.szExeFile;
        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            DWORD n = (DWORD)buf.size();
            if (QueryFullProcessImageNameW(h, 0, buf.data(), &n)) pi.path.assign(buf.data(), n);
            FILETIME c, e, k, u;
            if (GetProcessTimes(h, &c, &e, &k, &u)) pi.ctime = (ULONGLONG(c.dwHighDateTime) << 32) | c.dwLowDateTime;
            CloseHandle(h);
        }
        next.emplace(pid, std::move(pi));
    }
    CloseHandle(snap);
    g_cache.swap(next);
    out.reserve(g_cache.size());
    for (auto& kv : g_cache) out.push_back(kv.second);
}

// ------------------------------------------------------------ ETW

struct ProcEvent { DWORD pid, ppid; ULONGLONG ctime; std::wstring path; };

static const GUID KERNEL_PROCESS_PROVIDER = { 0x22fb2cd6, 0x0e7b, 0x422b, { 0xa0, 0xc7, 0x2f, 0xad, 0x1f, 0xd0, 0xe7, 0x16 } };
static const wchar_t ETW_SESSION[] = L"AppNetBlockerProcessTrace";

static std::mutex g_evMutex;
static std::vector<ProcEvent> g_events;
static std::atomic<bool> g_evPosted{ false };
static HWND g_evNotify;
static UINT g_evMsg;
static TRACEHANDLE g_session = 0;
static TRACEHANDLE g_trace = INVALID_PROCESSTRACE_HANDLE;
static HANDLE g_etwThread;

// \Device\HarddiskVolume3\dir\a.exe -> C:\dir\a.exe   (ETW thread only)
static std::wstring NtToDos(const std::wstring& nt) {
    static std::vector<std::pair<std::wstring, std::wstring>> drives;
    for (int attempt = 0; attempt < 2; attempt++) {
        for (auto& d : drives)
            if (nt.size() > d.first.size() && nt[d.first.size()] == L'\\' &&
                _wcsnicmp(nt.c_str(), d.first.c_str(), d.first.size()) == 0)
                return d.second + nt.substr(d.first.size());
        if (attempt) break;
        drives.clear();          // unknown device: (re)read the drive letters
        wchar_t letters[512];
        DWORD n = GetLogicalDriveStringsW(ARRAYSIZE(letters) - 1, letters);
        for (wchar_t* p = letters; p < letters + n && *p; p += wcslen(p) + 1) {
            wchar_t drv[3] = { p[0], L':', 0 }, dev[512];
            if (QueryDosDeviceW(drv, dev, ARRAYSIZE(dev))) drives.emplace_back(dev, drv);
        }
    }
    static const wchar_t mup[] = L"\\Device\\Mup\\";
    size_t ml = wcslen(mup);
    if (nt.size() > ml && _wcsnicmp(nt.c_str(), mup, ml) == 0) return L"\\\\" + nt.substr(ml);
    return std::wstring();
}

static bool GetProp(PEVENT_RECORD e, const wchar_t* name, std::vector<BYTE>& out) {
    PROPERTY_DATA_DESCRIPTOR d{};
    d.PropertyName = (ULONGLONG)name;
    d.ArrayIndex = ULONG_MAX;
    ULONG size = 0;
    if (TdhGetPropertySize(e, 0, nullptr, 1, &d, &size) != ERROR_SUCCESS || size == 0) return false;
    out.resize(size);
    return TdhGetProperty(e, 0, nullptr, 1, &d, size, out.data()) == ERROR_SUCCESS;
}

static void WINAPI OnEtwEvent(PEVENT_RECORD e) {
    if (e->EventHeader.EventDescriptor.Id != 1) return;          // ProcessStart
    std::vector<BYTE> b;
    ProcEvent ev{};
    if (!GetProp(e, L"ProcessID", b) || b.size() < 4) return;
    ev.pid = *(DWORD*)b.data();
    if (!GetProp(e, L"ParentProcessID", b) || b.size() < 4) return;
    ev.ppid = *(DWORD*)b.data();
    if (GetProp(e, L"CreateTime", b) && b.size() >= 8) ev.ctime = *(ULONGLONG*)b.data();
    if (!ev.ctime) ev.ctime = (ULONGLONG)e->EventHeader.TimeStamp.QuadPart;
    if (!GetProp(e, L"ImageName", b) || b.size() < 2 * sizeof(wchar_t)) return;
    std::wstring nt((const wchar_t*)b.data(), b.size() / sizeof(wchar_t));
    size_t z = nt.find(L'\0');
    if (z != std::wstring::npos) nt.resize(z);
    ev.path = NtToDos(nt);
    if (ev.path.empty()) return;
    {
        std::lock_guard<std::mutex> lock(g_evMutex);
        g_events.push_back(std::move(ev));
    }
    if (!g_evPosted.exchange(true)) PostMessageW(g_evNotify, g_evMsg, 0, 0);
}

static DWORD WINAPI EtwThread(LPVOID) {
    ProcessTrace(&g_trace, 1, nullptr, nullptr);
    return 0;
}

static ULONG StartSession(bool msTimer) {
    const size_t size = sizeof(EVENT_TRACE_PROPERTIES) + sizeof(ETW_SESSION);
    std::vector<BYTE> mem(size);
    auto* p = (EVENT_TRACE_PROPERTIES*)mem.data();
    // a previous instance that crashed leaves its session behind
    p->Wnode.BufferSize = (ULONG)size;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    ControlTraceW(0, ETW_SESSION, p, EVENT_TRACE_CONTROL_STOP);

    std::fill(mem.begin(), mem.end(), BYTE(0));
    p->Wnode.BufferSize = (ULONG)size;
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1;
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE | (msTimer ? EVENT_TRACE_USE_MS_FLUSH_TIMER : 0);
    p->FlushTimer = msTimer ? 100 : 1;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    return StartTraceW(&g_session, ETW_SESSION, p);
}

bool EtwStart(HWND notify, UINT msg) {
    g_evNotify = notify;
    g_evMsg = msg;
    if (StartSession(true) != ERROR_SUCCESS && StartSession(false) != ERROR_SUCCESS) { g_session = 0; return false; }

    ULONG r = EnableTraceEx2(g_session, &KERNEL_PROCESS_PROVIDER, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                             TRACE_LEVEL_INFORMATION, 0x10 /* WINEVENT_KEYWORD_PROCESS */, 0, 0, nullptr);
    if (r == ERROR_SUCCESS) {
        EVENT_TRACE_LOGFILEW lf{};
        lf.LoggerName = const_cast<wchar_t*>(ETW_SESSION);
        lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        lf.EventRecordCallback = OnEtwEvent;
        g_trace = OpenTraceW(&lf);
        if (g_trace != INVALID_PROCESSTRACE_HANDLE) g_etwThread = CreateThread(nullptr, 0, EtwThread, nullptr, 0, nullptr);
    }
    if (!g_etwThread) { EtwStop(); return false; }
    return true;
}

void EtwStop() {
    if (g_session) {
        const size_t size = sizeof(EVENT_TRACE_PROPERTIES) + sizeof(ETW_SESSION);
        std::vector<BYTE> mem(size);
        auto* p = (EVENT_TRACE_PROPERTIES*)mem.data();
        p->Wnode.BufferSize = (ULONG)size;
        p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        ControlTraceW(g_session, nullptr, p, EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
    }
    if (g_trace != INVALID_PROCESSTRACE_HANDLE) { CloseTrace(g_trace); g_trace = INVALID_PROCESSTRACE_HANDLE; }
    if (g_etwThread) { WaitForSingleObject(g_etwThread, 3000); CloseHandle(g_etwThread); g_etwThread = nullptr; }
}

// ------------------------------------------------------------ taint tracking

struct Taint { ULONGLONG ctime; ULONGLONG lastSeen; };
// lower-cased rule path -> processes that belong to that application's tree
static std::map<std::wstring, std::map<DWORD, Taint>> g_taints;

static std::wstring Lower(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

// Same process? Creation times from ETW and from GetProcessTimes are compared
// with a small tolerance.
static bool SameProc(ULONGLONG a, ULONGLONG b) {
    if (a == 0 || b == 0) return false;
    return (a > b ? a - b : b - a) < FT_SECOND / 2;
}

// Is `ppid` a tainted process that could really be the parent of a process
// created at `childTime`? (guards against PID reuse)
static bool ParentTainted(const std::map<DWORD, Taint>& t, DWORD ppid, ULONGLONG childTime) {
    auto it = t.find(ppid);
    if (it == t.end() || childTime == 0) return false;
    return childTime >= it->second.ctime && childTime <= it->second.lastSeen + 2 * FT_SECOND;
}

// Never auto-block these: a filter on them would cut networking for all of Windows.
static bool IsCriticalExe(const std::wstring& path) {
    static const wchar_t* names[] = { L"svchost.exe", L"services.exe", L"lsass.exe", L"csrss.exe",
                                      L"wininit.exe", L"winlogon.exe", L"smss.exe" };
    std::wstring f = FileNameOf(path);
    for (auto n : names) if (_wcsicmp(f.c_str(), n) == 0) return true;
    return false;
}

static bool Learn(Rule& r, const std::wstring& path, const std::wstring& selfPath) {
    if (path.empty() || IEq(path, r.path) || IEq(path, selfPath)) return false;
    if (!ChildQualifies(r, path) || IsCriticalExe(path)) return false;
    for (const ChildExe& c : r.children) if (IEq(c.path, path)) return false;
    r.children.push_back({ path, false });
    return true;
}

bool TrackerScan(Config& cfg, const std::wstring& selfPath, std::vector<size_t>& dirty, bool poll) {
    std::vector<ProcEvent> events;
    g_evPosted = false;
    {
        std::lock_guard<std::mutex> lock(g_evMutex);
        events.swap(g_events);
    }
    std::vector<ProcInfo> procs;
    if (poll) SnapshotProcesses(procs);
    if (events.empty() && !poll) return false;

    const ULONGLONG now = NowFileTime();
    bool any = false;

    // forget state of rules that no longer track children
    for (auto it = g_taints.begin(); it != g_taints.end();) {
        bool keep = false;
        for (const Rule& r : cfg.rules)
            if (r.enabled && r.childMode != CHILD_NONE && Lower(r.path) == it->first) { keep = true; break; }
        it = keep ? std::next(it) : g_taints.erase(it);
    }

    for (size_t ri = 0; ri < cfg.rules.size(); ri++) {
        Rule& r = cfg.rules[ri];
        if (!r.enabled || r.childMode == CHILD_NONE) continue;
        auto& T = g_taints[Lower(r.path)];
        bool changed = false;

        // 1) process-start events, in order
        for (const ProcEvent& ev : events) {
            if (IEq(ev.path, r.path)) {
                T[ev.pid] = { ev.ctime, ev.ctime };
            } else if (ParentTainted(T, ev.ppid, ev.ctime)) {
                T[ev.pid] = { ev.ctime, ev.ctime };
                changed |= Learn(r, ev.path, selfPath);
            }
        }

        // 2) snapshot of what is running now
        if (poll) {
            for (const ProcInfo& p : procs) {
                auto it = T.find(p.pid);
                if (it != T.end() && SameProc(it->second.ctime, p.ctime)) it->second.lastSeen = now;
                else if (!p.path.empty() && IEq(p.path, r.path)) T[p.pid] = { p.ctime, now };
            }
            for (bool grew = true; grew;) {
                grew = false;
                for (const ProcInfo& p : procs) {
                    auto it = T.find(p.pid);
                    if (it != T.end() && SameProc(it->second.ctime, p.ctime)) continue;
                    if (!ParentTainted(T, p.ppid, p.ctime)) continue;
                    T[p.pid] = { p.ctime, now };
                    grew = true;
                }
            }
            for (const ProcInfo& p : procs) {
                auto it = T.find(p.pid);
                if (it != T.end() && SameProc(it->second.ctime, p.ctime)) changed |= Learn(r, p.path, selfPath);
            }
            for (auto it = T.begin(); it != T.end();)
                it = (it->second.lastSeen + 60 * FT_SECOND < now) ? T.erase(it) : std::next(it);
        }

        if (changed) { dirty.push_back(ri); any = true; }
    }
    return any;
}
