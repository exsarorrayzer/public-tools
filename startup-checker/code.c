#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define ID_LIST 100
#define ID_REFRESH 101
#define ID_OPEN 102
#define ID_REMOVE 103
#define TEAL RGB(13, 115, 119)
#define TEAL_SEL RGB(20, 160, 133)
#define DARK RGB(30, 30, 30)
#define PANEL RGB(45, 45, 45)
#define WHITE RGB(255, 255, 255)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
    wchar_t *name, *location, *command;
    BOOL registry;
    HKEY hive;
    const wchar_t *keyPath;
} Item;

typedef struct { HKEY hive; const wchar_t *path; } RegSource;

static const RegSource SOURCES[] = {
    {HKEY_CURRENT_USER,  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"},
    {HKEY_CURRENT_USER,  L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"},
    {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"},
    {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"},
    {HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run"}
};

static Item *items;
static size_t itemCount, itemCap;
static HWND mainWnd, listWnd, buttonWnd;
static WNDPROC oldListProc;
static HFONT titleFont, textFont, boldFont;
static HBRUSH darkBrush, panelBrush, tealBrush;
static FILE *logFile;
static BOOL debugMode;
static int dpi = 96;

static int S(int v) { return MulDiv(v, dpi, 96); }

static void Format(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    _vsnwprintf(out, n - 1, fmt, args);
    out[n - 1] = L'\0';
    va_end(args);
}

static void Log(const wchar_t *level, const wchar_t *msg, const wchar_t *detail, DWORD code)
{
    wchar_t line[2048];
    SYSTEMTIME t;
    GetLocalTime(&t);
    Format(line, COUNT(line), L"%04u-%02u-%02u %02u:%02u:%02u [%ls] %ls: %ls (code %lu)\n",
           t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
           level, msg, detail, code);
    if (debugMode) OutputDebugStringW(line);
    if (logFile) { fputws(line, logFile); fflush(logFile); }
}

static void FreeItems(void)
{
    for (size_t i = 0; i < itemCount; i++) {
        free(items[i].name);
        free(items[i].location);
        free(items[i].command);
    }
    itemCount = 0;
}

static void AddItem(const wchar_t *name, const wchar_t *location, const wchar_t *command,
                    BOOL registry, HKEY hive, const wchar_t *keyPath)
{
    if (itemCount == itemCap) {
        size_t cap = itemCap ? itemCap * 2 : 32;
        Item *grown = realloc(items, cap * sizeof(*grown));
        if (!grown) { Log(L"ERROR", L"Out of memory", name, 0); return; }
        items = grown;
        itemCap = cap;
    }
    Item it = {_wcsdup(name), _wcsdup(location), _wcsdup(command), registry, hive, keyPath};
    if (!it.name || !it.location || !it.command) {
        free(it.name); free(it.location); free(it.command);
        Log(L"ERROR", L"Out of memory", name, 0);
        return;
    }
    items[itemCount] = it;

    LVITEMW row = {0};
    row.mask = LVIF_TEXT | LVIF_PARAM;
    row.iItem = (int)itemCount;
    row.pszText = L"\u2715";
    row.lParam = (LPARAM)itemCount;
    int idx = (int)SendMessageW(listWnd, LVM_INSERTITEMW, 0, (LPARAM)&row);
    if (idx >= 0) {
        wchar_t *cols[] = {it.name, it.location, it.command,
                           registry ? L"Registry" : L"Folder"};
        for (int c = 0; c < 4; c++) {
            LVITEMW sub = {0};
            sub.iSubItem = c + 1;
            sub.pszText = cols[c];
            SendMessageW(listWnd, LVM_SETITEMTEXTW, idx, (LPARAM)&sub);
        }
    }
    itemCount++;
}

static void LoadRegistry(const RegSource *src)
{
    HKEY key;
    LSTATUS rc = RegOpenKeyExW(src->hive, src->path, 0, KEY_READ | KEY_WOW64_64KEY, &key);
    if (rc != ERROR_SUCCESS) {
        if (rc != ERROR_FILE_NOT_FOUND) Log(L"WARN", L"Cannot open key", src->path, rc);
        return;
    }
    DWORD maxName = 0, maxData = 0;
    rc = RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                          &maxName, &maxData, NULL, NULL);
    if (rc != ERROR_SUCCESS) {
        Log(L"ERROR", L"Cannot query key", src->path, rc);
        RegCloseKey(key);
        return;
    }
    wchar_t *name = calloc(maxName + 1, sizeof(wchar_t));
    BYTE *data = malloc(maxData + 2 * sizeof(wchar_t));
    wchar_t location[512];
    Format(location, COUNT(location), L"%ls\\%ls",
           src->hive == HKEY_CURRENT_USER ? L"HKCU" : L"HKLM", src->path);

    for (DWORD i = 0; name && data; i++) {
        DWORD nameLen = maxName + 1, dataLen = maxData, type = 0;
        rc = RegEnumValueW(key, i, name, &nameLen, NULL, &type, data, &dataLen);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) { Log(L"WARN", L"Value read failed", location, rc); continue; }
        ZeroMemory(data + dataLen, 2 * sizeof(wchar_t));
        BOOL text = type == REG_SZ || type == REG_EXPAND_SZ;
        AddItem(name, location, text ? (wchar_t *)data : L"(non-string value)",
                TRUE, src->hive, src->path);
    }
    free(name);
    free(data);
    RegCloseKey(key);
}

static void LoadFolder(int csidl)
{
    wchar_t dir[MAX_PATH], pattern[MAX_PATH + 4], full[MAX_PATH * 2];
    if (FAILED(SHGetFolderPathW(NULL, csidl, NULL, SHGFP_TYPE_CURRENT, dir))) {
        Log(L"WARN", L"Cannot resolve startup folder", L"SHGetFolderPath", GetLastError());
        return;
    }
    Format(pattern, COUNT(pattern), L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) {
        Log(L"WARN", L"Cannot list folder", dir, GetLastError());
        return;
    }
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (_wcsicmp(fd.cFileName, L"desktop.ini") == 0) continue;
        Format(full, COUNT(full), L"%ls\\%ls", dir, fd.cFileName);
        AddItem(fd.cFileName, dir, full, FALSE, NULL, NULL);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

static void Refresh(void)
{
    SendMessageW(listWnd, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(listWnd);
    FreeItems();
    for (size_t i = 0; i < COUNT(SOURCES); i++) LoadRegistry(&SOURCES[i]);
    LoadFolder(CSIDL_STARTUP);
    LoadFolder(CSIDL_COMMON_STARTUP);
    SendMessageW(listWnd, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(listWnd, NULL, TRUE);
}

static Item *ItemAt(int row)
{
    LVITEMW q = {0};
    q.mask = LVIF_PARAM;
    q.iItem = row;
    if (row < 0 || !SendMessageW(listWnd, LVM_GETITEMW, 0, (LPARAM)&q)) return NULL;
    return (size_t)q.lParam < itemCount ? &items[q.lParam] : NULL;
}

static void RemoveItem(int row)
{
    Item *it = ItemAt(row);
    if (!it) return;
    wchar_t msg[1024];
    Format(msg, COUNT(msg), L"Are you sure you want to remove this startup item?\n\n%ls", it->name);
    if (MessageBoxW(mainWnd, msg, L"Confirmation", MB_YESNO | MB_ICONQUESTION) != IDYES) return;

    DWORD rc = ERROR_SUCCESS;
    if (it->registry) {
        HKEY key;
        rc = RegOpenKeyExW(it->hive, it->keyPath, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
        if (rc == ERROR_SUCCESS) {
            rc = RegDeleteValueW(key, it->name);
            RegCloseKey(key);
        }
    } else if (!DeleteFileW(it->command)) {
        rc = GetLastError();
    }

    if (rc == ERROR_SUCCESS) {
        Log(L"INFO", L"Removed", it->name, 0);
        Format(msg, COUNT(msg), L"Removed: %ls", it->name);
        MessageBoxW(mainWnd, msg, L"Success", MB_ICONINFORMATION);
        Refresh();
    } else {
        Log(L"ERROR", L"Remove failed", it->name, rc);
        if (rc == ERROR_ACCESS_DENIED)
            Format(msg, COUNT(msg), L"Permission denied. Run as administrator.");
        else
            Format(msg, COUNT(msg), L"Failed to remove (error %lu).", rc);
        MessageBoxW(mainWnd, msg, L"Error", MB_ICONERROR);
    }
}

static void OpenItem(int row)
{
    Item *it = ItemAt(row);
    if (!it) return;
    wchar_t text[1024];
    HINSTANCE result;
    if (it->registry) {
        result = ShellExecuteW(mainWnd, L"open", L"regedit.exe", NULL, NULL, SW_SHOWNORMAL);
    } else {
        Format(text, COUNT(text), L"/select,\"%ls\"", it->command);
        result = ShellExecuteW(mainWnd, L"open", L"explorer.exe", text, NULL, SW_SHOWNORMAL);
    }
    if ((INT_PTR)result <= 32) {
        Log(L"ERROR", L"Open failed", it->name, (DWORD)(INT_PTR)result);
        MessageBoxW(mainWnd, L"Failed to open.", L"Error", MB_ICONERROR);
    } else if (it->registry) {
        Format(text, COUNT(text), L"Registry Editor opened.\n\nNavigate to:\n%ls\n\nValue: %ls",
               it->location, it->name);
        MessageBoxW(mainWnd, text, L"Registry Path", MB_ICONINFORMATION);
    }
}

static LRESULT CALLBACK ListProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NOTIFY && ((NMHDR *)lp)->code == NM_CUSTOMDRAW &&
        ((NMHDR *)lp)->hwndFrom == ListView_GetHeader(wnd)) {
        NMCUSTOMDRAW *cd = (NMCUSTOMDRAW *)lp;
        if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
            wchar_t text[64] = L"";
            HDITEMW hd = {0};
            hd.mask = HDI_TEXT;
            hd.pszText = text;
            hd.cchTextMax = (int)COUNT(text);
            SendMessageW(cd->hdr.hwndFrom, HDM_GETITEMW, cd->dwItemSpec, (LPARAM)&hd);
            FillRect(cd->hdc, &cd->rc, tealBrush);
            SetBkMode(cd->hdc, TRANSPARENT);
            SetTextColor(cd->hdc, WHITE);
            HGDIOBJ old = SelectObject(cd->hdc, boldFont);
            RECT r = cd->rc;
            r.left += S(6);
            DrawTextW(cd->hdc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            SelectObject(cd->hdc, old);
            return CDRF_SKIPDEFAULT;
        }
    }
    return CallWindowProcW(oldListProc, wnd, msg, wp, lp);
}

static void Layout(int w, int h)
{
    MoveWindow(buttonWnd, w - S(130), S(13), S(110), S(34), TRUE);
    MoveWindow(listWnd, S(20), S(80), max(w - S(40), 0), max(h - S(100), 0), TRUE);
    RECT r;
    GetClientRect(listWnd, &r);
    int flex = max(r.right - S(140) - GetSystemMetrics(SM_CXVSCROLL), S(450));
    int widths[] = {S(40), flex * 200 / 750, flex * 250 / 750, flex * 300 / 750, S(100)};
    for (int c = 0; c < 5; c++) ListView_SetColumnWidth(listWnd, c, widths[c]);
}

static HFONT MakeFont(int points, int weight)
{
    return CreateFontW(-MulDiv(points, dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                       0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

static void CreateUI(HWND wnd)
{
    mainWnd = wnd;
    buttonWnd = CreateWindowW(L"BUTTON", L"\u27F3 Refresh", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                              0, 0, 0, 0, wnd, (HMENU)ID_REFRESH, NULL, NULL);
    listWnd = CreateWindowExW(0, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                              0, 0, 0, 0, wnd, (HMENU)ID_LIST, NULL, NULL);
    if (!listWnd || !buttonWnd) return;
    ListView_SetExtendedListViewStyle(listWnd, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    ListView_SetBkColor(listWnd, PANEL);
    ListView_SetTextBkColor(listWnd, PANEL);
    ListView_SetTextColor(listWnd, WHITE);
    SendMessageW(listWnd, WM_SETFONT, (WPARAM)textFont, TRUE);
    oldListProc = (WNDPROC)SetWindowLongPtrW(listWnd, GWLP_WNDPROC, (LONG_PTR)ListProc);
    wchar_t *heads[] = {L"", L"Name", L"Location", L"Command", L"Type"};
    for (int c = 0; c < 5; c++) {
        LVCOLUMNW col = {0};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = heads[c];
        col.cx = S(100);
        SendMessageW(listWnd, LVM_INSERTCOLUMNW, c, (LPARAM)&col);
    }
}

static LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        CreateUI(wnd);
        return (listWnd && buttonWnd) ? 0 : -1;
    case WM_SIZE:
        Layout(LOWORD(lp), HIWORD(lp));
        InvalidateRect(wnd, NULL, TRUE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        RECT r;
        GetClientRect(wnd, &r);
        FillRect(dc, &r, darkBrush);
        r.bottom = S(60);
        FillRect(dc, &r, panelBrush);
        r.left = S(20);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, WHITE);
        HGDIOBJ old = SelectObject(dc, titleFont);
        DrawTextW(dc, L"Startup Manager", -1, &r, DT_SINGLELINE | DT_VCENTER);
        SelectObject(dc, old);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *d = (DRAWITEMSTRUCT *)lp;
        FillRect(d->hDC, &d->rcItem, tealBrush);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, WHITE);
        HGDIOBJ old = SelectObject(d->hDC, textFont);
        DrawTextW(d->hDC, L"\u27F3 Refresh", -1, &d->rcItem,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(d->hDC, old);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_REFRESH) Refresh();
        return 0;
    case WM_NOTIFY: {
        NMHDR *hdr = (NMHDR *)lp;
        if (hdr->idFrom != ID_LIST) break;
        if (hdr->code == NM_CUSTOMDRAW) {
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                BOOL sel = ListView_GetItemState(listWnd, (int)cd->nmcd.dwItemSpec,
                                                 LVIS_SELECTED) != 0;
                cd->clrText = WHITE;
                cd->clrTextBk = sel ? TEAL_SEL : PANEL;
                cd->nmcd.uItemState &= ~CDIS_SELECTED;
            }
            return CDRF_DODEFAULT;
        }
        if (hdr->code == NM_DBLCLK) {
            NMITEMACTIVATE *a = (NMITEMACTIVATE *)lp;
            if (a->iItem >= 0 && a->iSubItem == 0) RemoveItem(a->iItem);
        }
        if (hdr->code == NM_RCLICK) {
            int row = ((NMITEMACTIVATE *)lp)->iItem;
            if (row < 0) return 0;
            ListView_SetItemState(listWnd, row, LVIS_SELECTED, LVIS_SELECTED);
            HMENU menu = CreatePopupMenu();
            if (!menu) return 0;
            AppendMenuW(menu, MF_STRING, ID_OPEN, L"Open in Explorer");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, ID_REMOVE, L"Remove");
            POINT p;
            GetCursorPos(&p);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                     p.x, p.y, 0, wnd, NULL);
            DestroyMenu(menu);
            if (cmd == ID_OPEN) OpenItem(row);
            if (cmd == ID_REMOVE) RemoveItem(row);
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdLine, int show)
{
    (void)prev; (void)cmdLine;
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        if (wcscmp(argv[i], L"--debug") == 0) {
            debugMode = TRUE;
        } else if (wcscmp(argv[i], L"--log") == 0 && i + 1 < argc && !logFile) {
            logFile = _wfopen(argv[++i], L"a, ccs=UTF-8");
            if (!logFile) MessageBoxW(NULL, L"Cannot open log file.", L"Warning", MB_ICONWARNING);
        } else {
            MessageBoxW(NULL, L"Usage: startup_manager.exe [--debug] [--log <file>]",
                        L"Startup Manager", MB_ICONINFORMATION);
            LocalFree(argv);
            if (logFile) fclose(logFile);
            return 2;
        }
    }
    LocalFree(argv);

    SetProcessDPIAware();
    HDC screen = GetDC(NULL);
    if (screen) { dpi = GetDeviceCaps(screen, LOGPIXELSX); ReleaseDC(NULL, screen); }
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&icc);

    darkBrush = CreateSolidBrush(DARK);
    panelBrush = CreateSolidBrush(PANEL);
    tealBrush = CreateSolidBrush(TEAL);
    titleFont = MakeFont(18, FW_BOLD);
    textFont = MakeFont(10, FW_NORMAL);
    boldFont = MakeFont(11, FW_BOLD);

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"StartupManagerWindow";

    int exitCode = 1;
    if (RegisterClassW(&wc) &&
        CreateWindowW(wc.lpszClassName, L"Startup Manager",
                      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                      S(900), S(600), NULL, NULL, inst, NULL)) {
        Refresh();
        ShowWindow(mainWnd, show);
        MSG m;
        while (GetMessageW(&m, NULL, 0, 0) > 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        exitCode = (int)m.wParam;
    } else {
        Log(L"ERROR", L"Window creation failed", L"startup", GetLastError());
        MessageBoxW(NULL, L"Failed to create window.", L"Error", MB_ICONERROR);
    }

    FreeItems();
    free(items);
    DeleteObject(darkBrush); DeleteObject(panelBrush); DeleteObject(tealBrush);
    DeleteObject(titleFont); DeleteObject(textFont); DeleteObject(boldFont);
    if (logFile) fclose(logFile);
    return exitCode;
}
