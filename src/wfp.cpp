// Windows Filtering Platform: one BLOCK filter per executable, per layer.
//   outbound -> FWPM_LAYER_ALE_AUTH_CONNECT_V4/V6
//   inbound  -> FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4/V6
#include "common.h"
#include <rpc.h>
#include <fwpmu.h>

static const GUID PROVIDER_KEY = { 0x6b1f6c0e, 0x3a52, 0x4d0b, { 0x9c, 0x41, 0x52, 0x7e, 0x1d, 0x8a, 0x40, 0x11 } };
static const GUID SUBLAYER_KEY = { 0x6b1f6c0e, 0x3a52, 0x4d0b, { 0x9c, 0x41, 0x52, 0x7e, 0x1d, 0x8a, 0x40, 0x12 } };

static HANDLE g_engine = nullptr;
static bool g_demo = false;

void WfpSetDemo(bool on) { g_demo = on; }

static const GUID* const ALL_LAYERS[4] = {
    &FWPM_LAYER_ALE_AUTH_CONNECT_V4, &FWPM_LAYER_ALE_AUTH_CONNECT_V6,
    &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V6,
};

std::wstring ErrorText(DWORD err) {
    wchar_t buf[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0,
                             buf, ARRAYSIZE(buf), nullptr);
    while (n && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' || buf[n - 1] == L' ' || buf[n - 1] == L'.')) buf[--n] = 0;
    wchar_t code[32];
    swprintf_s(code, L"0x%08X", err);
    return n ? std::wstring(buf) + L" (" + code + L")" : std::wstring(code);
}

DWORD WfpOpen() {
    if (g_demo || g_engine) return ERROR_SUCCESS;
    FWPM_SESSION0 session{};
    session.displayData.name = const_cast<wchar_t*>(L"AppNetBlocker");
    session.txnWaitTimeoutInMSec = 5000;
    DWORD r = FwpmEngineOpen0(nullptr, RPC_C_AUTHN_DEFAULT, nullptr, &session, &g_engine);
    if (r != ERROR_SUCCESS) { g_engine = nullptr; return r; }

    r = FwpmTransactionBegin0(g_engine, 0);
    if (r != ERROR_SUCCESS) { WfpClose(); return r; }

    FWPM_PROVIDER0 prov{};
    prov.providerKey = PROVIDER_KEY;
    prov.displayData.name = const_cast<wchar_t*>(L"AppNetBlocker");
    prov.displayData.description = const_cast<wchar_t*>(L"Per-application network blocking");
    prov.flags = FWPM_PROVIDER_FLAG_PERSISTENT;
    r = FwpmProviderAdd0(g_engine, &prov, nullptr);
    if (r == FWP_E_ALREADY_EXISTS) r = ERROR_SUCCESS;

    if (r == ERROR_SUCCESS) {
        FWPM_SUBLAYER0 sub{};
        sub.subLayerKey = SUBLAYER_KEY;
        sub.displayData.name = const_cast<wchar_t*>(L"AppNetBlocker");
        sub.displayData.description = const_cast<wchar_t*>(L"AppNetBlocker block filters");
        sub.flags = FWPM_SUBLAYER_FLAG_PERSISTENT;
        sub.providerKey = const_cast<GUID*>(&PROVIDER_KEY);
        sub.weight = 0xFFFF;
        r = FwpmSubLayerAdd0(g_engine, &sub, nullptr);
        if (r == FWP_E_ALREADY_EXISTS) r = ERROR_SUCCESS;
    }

    if (r == ERROR_SUCCESS) r = FwpmTransactionCommit0(g_engine);
    else FwpmTransactionAbort0(g_engine);
    if (r != ERROR_SUCCESS) WfpClose();
    return r;
}

void WfpClose() {
    if (g_engine) { FwpmEngineClose0(g_engine); g_engine = nullptr; }
}

void WfpDeleteAllOurs() {
    if (!g_engine) return;
    std::vector<UINT64> ids;
    for (const GUID* layer : ALL_LAYERS) {
        FWPM_FILTER_ENUM_TEMPLATE0 tpl{};
        tpl.providerKey = const_cast<GUID*>(&PROVIDER_KEY);
        tpl.layerKey = *layer;
        tpl.enumType = FWP_FILTER_ENUM_OVERLAPPING;
        tpl.actionMask = 0xFFFFFFFF;
        HANDLE h = nullptr;
        if (FwpmFilterCreateEnumHandle0(g_engine, &tpl, &h) != ERROR_SUCCESS) continue;
        for (;;) {
            FWPM_FILTER0** entries = nullptr;
            UINT32 n = 0;
            if (FwpmFilterEnum0(g_engine, h, 128, &entries, &n) != ERROR_SUCCESS || n == 0) {
                if (entries) FwpmFreeMemory0(reinterpret_cast<void**>(&entries));
                break;
            }
            for (UINT32 i = 0; i < n; i++) ids.push_back(entries[i]->filterId);
            FwpmFreeMemory0(reinterpret_cast<void**>(&entries));
        }
        FwpmFilterDestroyEnumHandle0(g_engine, h);
    }
    for (UINT64 id : ids) FwpmFilterDeleteById0(g_engine, id);
}

void WfpRemoveEverything() {
    if (!g_engine) return;
    WfpDeleteAllOurs();
    FwpmSubLayerDeleteByKey0(g_engine, &SUBLAYER_KEY);
    FwpmProviderDeleteByKey0(g_engine, &PROVIDER_KEY);
}

static DWORD AddBlock(const std::wstring& exe, int dir, bool allowLoopback, bool persist, std::vector<UINT64>& ids) {
    FWP_BYTE_BLOB* appId = nullptr;
    DWORD r = FwpmGetAppIdFromFileName0(exe.c_str(), &appId);
    if (r != ERROR_SUCCESS) return r;

    std::wstring name = L"AppNetBlocker: " + FileNameOf(exe);

    FWPM_FILTER_CONDITION0 cond[2]{};
    cond[0].fieldKey = FWPM_CONDITION_ALE_APP_ID;
    cond[0].matchType = FWP_MATCH_EQUAL;
    cond[0].conditionValue.type = FWP_BYTE_BLOB_TYPE;
    cond[0].conditionValue.byteBlob = appId;
    // "block unless the traffic is loopback"
    cond[1].fieldKey = FWPM_CONDITION_FLAGS;
    cond[1].matchType = FWP_MATCH_FLAGS_NONE_SET;
    cond[1].conditionValue.type = FWP_UINT32;
    cond[1].conditionValue.uint32 = FWP_CONDITION_FLAG_IS_LOOPBACK;

    for (int i = 0; i < 4 && r == ERROR_SUCCESS; i++) {
        bool outbound = i < 2;
        if (!(dir & (outbound ? DIR_OUT : DIR_IN))) continue;
        FWPM_FILTER0 f{};
        f.displayData.name = const_cast<wchar_t*>(name.c_str());
        f.displayData.description = const_cast<wchar_t*>(exe.c_str());
        f.providerKey = const_cast<GUID*>(&PROVIDER_KEY);
        f.layerKey = *ALL_LAYERS[i];
        f.subLayerKey = SUBLAYER_KEY;
        f.weight.type = FWP_EMPTY;
        f.action.type = FWP_ACTION_BLOCK;
        f.flags = persist ? FWPM_FILTER_FLAG_PERSISTENT : 0;
        f.numFilterConditions = allowLoopback ? 2 : 1;
        f.filterCondition = cond;
        UINT64 id = 0;
        r = FwpmFilterAdd0(g_engine, &f, nullptr, &id);
        if (r == ERROR_SUCCESS) ids.push_back(id);
    }
    FwpmFreeMemory0(reinterpret_cast<void**>(&appId));
    return r;
}

void ApplyRule(Rule& r, bool persist) {
    if (g_demo) { r.filterIds.clear(); r.lastError = 0; r.missing = 0; return; }
    if (!g_engine) { r.filterIds.clear(); r.lastError = ERROR_NOT_READY; return; }

    // Old filters are replaced inside one transaction so the app is never
    // left unblocked in between.
    bool txn = FwpmTransactionBegin0(g_engine, 0) == ERROR_SUCCESS;
    for (UINT64 id : r.filterIds) FwpmFilterDeleteById0(g_engine, id);
    r.filterIds.clear();
    r.lastError = 0;
    r.missing = 0;

    if (r.enabled) {
        DWORD e = AddBlock(r.path, r.dir, r.allowLoopback, persist, r.filterIds);
        if (e != ERROR_SUCCESS) {
            r.lastError = e;
        } else {
            for (const ChildExe& c : r.children) {
                if (c.excluded || !ChildQualifies(r, c.path)) continue;
                if (AddBlock(c.path, r.dir, r.allowLoopback, persist, r.filterIds) != ERROR_SUCCESS) r.missing++;
            }
        }
    }
    if (txn) {
        DWORD e = FwpmTransactionCommit0(g_engine);
        if (e != ERROR_SUCCESS) { r.lastError = e; r.filterIds.clear(); }
    }
}
