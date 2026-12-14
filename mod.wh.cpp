// ==WindhawkMod==
// @id              hide-home-gallery-explorer
// @name            Hide Home, Gallery, OneDrive & Network in Explorer
// @description     Hides "Home", "Gallery", "OneDrive" and "Network" from File Explorer's navigation pane on Windows 11 without changing the folder Explorer opened, and removes the leftover separator/gap. Each item has its own toggle.
// @version         1.0
// @author          rvero
// @github          https://github.com/rvero
// @include         %SystemRoot%\explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32
// ==/WindhawkMod==


// ==WindhawkModReadme==
/*
# Hide Home, Gallery, OneDrive & Network in Explorer

Clean up the File Explorer navigation pane on Windows 11. Hide **Home**, **Gallery**, **OneDrive** and **Network** with one toggle each, with no leftover separator line or empty gap, and without Explorer jumping to another folder.

![Before and after](https://i.imgur.com/7tUkgyR.png)

## Features

- **One toggle per item**: Home, Gallery, OneDrive and Network can each be hidden or shown independently.
- **Hidden at the source**: the items are never created, so nothing is deleted from the tree and no separator or blank space is left behind.
- **No navigation side effects**: Explorer stays on the folder it opened; it does not switch to Desktop when Home is hidden.
- **No flicker, no polling** in the default setup.
- **Fully reversible**: turn an item off, or unload the mod, and it comes back.
- **Extra entries** (optional): hide any other navigation pane entry by name.

## How it works

The mod sets the per-user value `System.IsPinnedToNameSpaceTree` to `0` under
`HKCU\Software\Classes\CLSID\{item CLSID}` for every item you choose to hide. This is the same mechanism Windows
uses to decide what is pinned to the navigation pane, so Explorer simply builds the pane without those entries.
When you show an item again, or unload the mod, the value is set back to `1`.

| Item | CLSID |
|------|-------|
| Home | `{f874310e-b6b7-47dc-bc84-b9e6b38f5903}` |
| Gallery | `{e88865ea-0e1c-4e20-9aa6-edcd0212c87c}` |
| OneDrive | `{018D5C66-4533-4307-9B53-224DE2ED1FE6}` |
| Network | `{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}` |

Only your user account is affected. No administrator rights and no system files are touched.

## Settings

| Setting | Default | Description |
|---------|---------|-------------|
| Home / Gallery / OneDrive / Network | on | Hide the item (off = show it) |
| Extra entries to hide | empty | Names of other navigation pane entries to hide, separated by comma, semicolon or new line |
| Match mode | exact | How those names are matched: exact, contains or starts with |
| Case sensitive | off | Case sensitivity for those names |

## Notes

- Changes apply to **newly opened** Explorer windows. If an already open window still shows the old pane, close and reopen it, or restart `explorer.exe` once.
- Hiding Home removes it from the pane only. Explorer can still open on the Home page; to start somewhere else, change **Open File Explorer to** in Folder Options.
- "Extra entries" have no registry switch, so they are removed from the navigation tree at runtime (checked twice a second). Use them only if you need them.
- Network is only hidden from the navigation pane; network access itself is not affected.

## Credits

Fork of the original *Hide Home, Gallery & OneDrive in Explorer* mod by rinosaur681.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- hide:
  - home: true
    $name: Home
  - gallery: true
    $name: Gallery
  - onedrive: true
    $name: OneDrive
  - network: true
    $name: Network
  $name: Items to hide
  $description: Turn on to hide an item from the navigation pane, turn off to show it. Applies to newly opened Explorer windows.

- custom:
  - list: ""
    $name: Extra entries to hide
    $description: Names of other navigation pane entries to hide, separated by comma, semicolon or new line (for example "Linux; Libraries"). Leave empty to disable.
  - matchMode: exact
    $name: Match mode
    $options:
    - exact: Exact match
    - contains: Contains
    - startsWith: Starts with
  - caseSensitive: false
    $name: Case sensitive
  $name: Extra entries
*/
// ==/WindhawkModSettings==

#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <cwctype>

#pragma comment(lib, "comctl32.lib")

struct {
    bool hideHome;
    bool hideGallery;
    bool hideOneDrive;
    bool hideNetwork;

    bool customCaseSensitive;
    int customMatchMode; // 0=exact, 1=contains, 2=startsWith
    std::vector<std::wstring> customTexts;
} g_settings;

// Snapshot of the "extra entries" rules, used by the worker thread
struct CustomRules {
    std::vector<std::wstring> texts;
    bool caseSensitive;
    int mode;
};

static const int kScanIntervalMs = 500;

static CRITICAL_SECTION g_cs; // protects the custom* settings
static volatile bool g_stopWorker = false;
static HANDLE g_workerThread = NULL;

// ---------------- Utilities ----------------

static bool iequals(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (towlower(a[i]) != towlower(b[i])) return false;
    }
    return true;
}

static std::wstring trim(const std::wstring& s) {
    size_t i = 0, j = s.size();
    while (i < j && iswspace(s[i])) ++i;
    while (j > i && iswspace(s[j - 1])) --j;
    return s.substr(i, j - i);
}

static std::vector<std::wstring> split_multi(const std::wstring& s) {
    std::vector<std::wstring> out;
    std::wstring token;
    for (wchar_t ch : s) {
        if (ch == L',' || ch == L';' || ch == L'\n' || ch == L'\r') {
            std::wstring t = trim(token);
            if (!t.empty()) out.push_back(t);
            token.clear();
        } else {
            token.push_back(ch);
        }
    }
    std::wstring t = trim(token);
    if (!t.empty()) out.push_back(t);
    return out;
}

static std::wstring to_lower(std::wstring s) {
    for (auto& c : s) c = towlower(c);
    return s;
}

static bool match_string(const std::wstring& text, const std::wstring& pattern, bool caseSensitive, int mode) {
    if (pattern.empty()) return false;
    if (caseSensitive) {
        switch (mode) {
        case 1:  return text.find(pattern) != std::wstring::npos;
        case 2:  return text.rfind(pattern, 0) == 0;
        default: return text == pattern;
        }
    }
    switch (mode) {
    case 1:  return to_lower(text).find(to_lower(pattern)) != std::wstring::npos;
    case 2:  return to_lower(text).rfind(to_lower(pattern), 0) == 0;
    default: return iequals(text, pattern);
    }
}

// Recursively find a child window by class name
static HWND FindChildByClass(HWND parent, const wchar_t* cls) {
    for (HWND h = FindWindowEx(parent, NULL, NULL, NULL); h; h = FindWindowEx(parent, h, NULL, NULL)) {
        wchar_t c[256] = {};
        GetClassNameW(h, c, 255);
        if (wcscmp(c, cls) == 0) return h;
        HWND deeper = FindChildByClass(h, cls);
        if (deeper) return deeper;
    }
    return NULL;
}

// Visible Explorer windows (CabinetWClass) belonging to THIS process
static std::vector<HWND> GetExplorerWindows() {
    struct EnumCtx {
        std::vector<HWND>* windows;
        DWORD pid;
    } ctx{};

    std::vector<HWND> result;
    ctx.windows = &result;
    ctx.pid = GetCurrentProcessId();

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* ctx = reinterpret_cast<EnumCtx*>(lParam);

        wchar_t cls[256] = {};
        GetClassNameW(hwnd, cls, 255);
        if (wcscmp(cls, L"CabinetWClass") != 0 || !IsWindowVisible(hwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == ctx->pid) ctx->windows->push_back(hwnd);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return result;
}

static HWND GetExplorerNavTree(HWND explorerHwnd) {
    return FindChildByClass(explorerHwnd, L"SysTreeView32");
}

static std::wstring GetTreeItemText(HWND hTree, HTREEITEM hItem) {
    wchar_t buf[512];
    buf[0] = L'\0';
    TVITEMW tvi = {};
    tvi.mask = TVIF_TEXT;
    tvi.hItem = hItem;
    tvi.pszText = buf;
    tvi.cchTextMax = ARRAYSIZE(buf);
    if (SendMessageW(hTree, TVM_GETITEMW, 0, (LPARAM)&tvi)) {
        return std::wstring(buf);
    }
    return L"";
}

// ---------------- Registry method (Home / Gallery / OneDrive / Network) ----------------

struct RegItem {
    const wchar_t* clsid;
    const bool* hide;
};

static void SetPinned(const wchar_t* clsid, bool pinned) {
    std::wstring sub = L"Software\\Classes\\CLSID\\";
    sub += clsid;
    DWORD v = pinned ? 1 : 0;
    LONG r = RegSetKeyValueW(HKEY_CURRENT_USER, sub.c_str(), L"System.IsPinnedToNameSpaceTree",
                             REG_DWORD, &v, sizeof(v));
    if (r != ERROR_SUCCESS) {
        Wh_Log(L"[HideNav] RegSetKeyValue failed (%ld) for %s", r, clsid);
    }
}

// restoreAll = true -> every item back to pinned (used on unload)
static void ApplyRegistry(bool restoreAll) {
    const RegItem items[] = {
        { L"{f874310e-b6b7-47dc-bc84-b9e6b38f5903}", &g_settings.hideHome },     // Home
        { L"{e88865ea-0e1c-4e20-9aa6-edcd0212c87c}", &g_settings.hideGallery },  // Gallery
        { L"{018D5C66-4533-4307-9B53-224DE2ED1FE6}", &g_settings.hideOneDrive }, // OneDrive
        { L"{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}", &g_settings.hideNetwork },  // Network
    };
    for (const auto& it : items) {
        SetPinned(it.clsid, restoreAll ? true : !*it.hide);
    }
}

// ---------------- Extra entries (tree pruning) ----------------

static bool IsSelfOrDescendant(HWND hTree, HTREEITEM ancestor, HTREEITEM node) {
    for (HTREEITEM n = node; n; n = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_PARENT, (LPARAM)n)) {
        if (n == ancestor) return true;
    }
    return false;
}

// Delete an item without letting the TreeView auto-select a neighbour
// (which would make Explorer navigate to it).
static void DeleteTreeItemSafely(HWND hTree, HTREEITEM item) {
    HTREEITEM sel = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_CARET, 0);
    if (sel && IsSelfOrDescendant(hTree, item, sel)) {
        SendMessageW(hTree, TVM_SELECTITEM, TVGN_CARET, 0);
    }
    SendMessageW(hTree, TVM_DELETEITEM, 0, (LPARAM)item);
}

// Count (or delete) items matching the rules; returns how many were affected
static int PruneCustom(HWND hTree, HTREEITEM hItem, const CustomRules& rules, bool deleteItems) {
    if (!hItem) return 0;

    int affected = 0;

    // Collect siblings first (deleting the current one invalidates sibling links)
    std::vector<HTREEITEM> siblings;
    for (HTREEITEM s = hItem; s; s = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)s)) {
        siblings.push_back(s);
    }

    for (HTREEITEM s : siblings) {
        HTREEITEM child = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s);
        if (child) affected += PruneCustom(hTree, child, rules, deleteItems);

        std::wstring text = GetTreeItemText(hTree, s);
        for (const auto& pat : rules.texts) {
            if (match_string(text, pat, rules.caseSensitive, rules.mode)) {
                if (deleteItems) DeleteTreeItemSafely(hTree, s);
                ++affected;
                break;
            }
        }
    }
    return affected;
}

static void RemoveCustomItems(HWND hTree, const CustomRules& rules) {
    HTREEITEM root = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    if (!root) return;

    // Dry run first: don't touch redraw when there is nothing to remove
    if (PruneCustom(hTree, root, rules, false) <= 0) return;

    SendMessageW(hTree, WM_SETREDRAW, FALSE, 0);
    root = (HTREEITEM)SendMessageW(hTree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    int deleted = PruneCustom(hTree, root, rules, true);
    SendMessageW(hTree, WM_SETREDRAW, TRUE, 0);

    if (deleted > 0) {
        InvalidateRect(hTree, nullptr, TRUE);
        UpdateWindow(hTree);
        Wh_Log(L"[HideNav] Removed %d extra entries", deleted);
    }
}

// ---------------- Windhawk integration ----------------

static void LoadSettings() {
    bool hideHome     = !!Wh_GetIntSetting(L"hide.home");
    bool hideGallery  = !!Wh_GetIntSetting(L"hide.gallery");
    bool hideOneDrive = !!Wh_GetIntSetting(L"hide.onedrive");
    bool hideNetwork  = !!Wh_GetIntSetting(L"hide.network");

    bool caseSensitive = !!Wh_GetIntSetting(L"custom.caseSensitive");

    int mode = 0; // exact
    if (PCWSTR s = Wh_GetStringSetting(L"custom.matchMode")) {
        if (wcscmp(s, L"contains") == 0) mode = 1;
        else if (wcscmp(s, L"startsWith") == 0) mode = 2;
        Wh_FreeStringSetting(s);
    }

    std::vector<std::wstring> texts;
    if (PCWSTR s = Wh_GetStringSetting(L"custom.list")) {
        texts = split_multi(s);
        Wh_FreeStringSetting(s);
    }

    EnterCriticalSection(&g_cs);
    g_settings.hideHome = hideHome;
    g_settings.hideGallery = hideGallery;
    g_settings.hideOneDrive = hideOneDrive;
    g_settings.hideNetwork = hideNetwork;
    g_settings.customCaseSensitive = caseSensitive;
    g_settings.customMatchMode = mode;
    g_settings.customTexts = std::move(texts);
    LeaveCriticalSection(&g_cs);

    Wh_Log(L"[HideNav] Settings: home=%d gallery=%d onedrive=%d network=%d extraEntries=%d",
           hideHome, hideGallery, hideOneDrive, hideNetwork, (int)g_settings.customTexts.size());
}

// Worker thread: only needed for "extra entries"; idle otherwise
static DWORD WINAPI WorkerProc(LPVOID) {
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_TREEVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    while (!g_stopWorker) {
        CustomRules rules;
        EnterCriticalSection(&g_cs);
        rules.texts = g_settings.customTexts;
        rules.caseSensitive = g_settings.customCaseSensitive;
        rules.mode = g_settings.customMatchMode;
        LeaveCriticalSection(&g_cs);

        if (!rules.texts.empty()) {
            for (HWND ex : GetExplorerWindows()) {
                HWND tree = GetExplorerNavTree(ex);
                if (tree && IsWindow(tree)) RemoveCustomItems(tree, rules);
            }
        }

        for (int ms = 0; ms < kScanIntervalMs && !g_stopWorker; ms += 50) {
            Sleep(50);
        }
    }
    return 0;
}

BOOL Wh_ModInit() {
    InitializeCriticalSection(&g_cs);
    LoadSettings();
    ApplyRegistry(false);

    g_stopWorker = false;
    g_workerThread = CreateThread(nullptr, 0, WorkerProc, nullptr, 0, nullptr);
    return TRUE;
}

void Wh_ModUninit() {
    g_stopWorker = true;
    if (g_workerThread) {
        WaitForSingleObject(g_workerThread, 4000);
        CloseHandle(g_workerThread);
        g_workerThread = NULL;
    }
    ApplyRegistry(true); // everything pinned again
    DeleteCriticalSection(&g_cs);
}

void Wh_ModSettingsChanged() {
    LoadSettings();
    ApplyRegistry(false);
}