#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define ID_BROWSE    101
#define ID_CRITERION 102
#define ID_PROCESS   103
#define ID_STATUS    104
#define ID_METRICS   105

static HWND hStatus, hMetrics, hCriterion, hProcess, hBrowse;
static wchar_t sourcePath[MAX_PATH] = L"";

static void trim_w(wchar_t *s) {
    wchar_t *p = s;
    while (*p && iswspace(*p)) p++;
    if (p != s) memmove(s, p, (wcslen(p) + 1) * sizeof(wchar_t));
    size_t n = wcslen(s);
    while (n > 0 && iswspace(s[n-1])) s[--n] = 0;
}

static void lower_w(wchar_t *s) {
    for (; *s; ++s) *s = (wchar_t)towlower(*s);
}

static const wchar_t *basename_w(const wchar_t *p) {
    const wchar_t *a = wcsrchr(p, L'\\');
    const wchar_t *b = wcsrchr(p, L'/');
    const wchar_t *m = a > b ? a : b;
    return m ? m + 1 : p;
}

static FILE *open_utf8(const wchar_t *path, const wchar_t *mode) {
    return _wfopen(path, mode);
}

static void analyze_file(const wchar_t *path, int *total, int *wf) {
    *total = 0; *wf = 0;
    FILE *f = open_utf8(path, L"r");
    if (!f) return;
    char buf[4096];
    while (fgets(buf, sizeof(buf), f)) {
        (*total)++;
        char *t = buf;
        while (*t && isspace((unsigned char)*t)) t++;
        if (*t && strchr(t, ':')) (*wf)++;
    }
    fclose(f);
}

static void on_browse(HWND hwnd) {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Text Files (*.txt)\0*.txt\0All Files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;

    if (GetOpenFileNameW(&ofn)) {
        wcscpy(sourcePath, file);
        SetWindowTextW(hStatus, basename_w(sourcePath));

        int total = 0, wf = 0;
        analyze_file(sourcePath, &total, &wf);
        wchar_t buf[256];
        swprintf(buf, 256, L"Total Records: %d | Well-Formed: %d", total, wf);
        SetWindowTextW(hMetrics, buf);
    }
}

static void on_process(HWND hwnd) {
    if (!sourcePath[0]) {
        MessageBoxW(hwnd, L"Target source file selection is mandatory.",
                    L"Validation Error", MB_OK | MB_ICONWARNING);
        return;
    }

    wchar_t critW[512];
    GetWindowTextW(hCriterion, critW, 512);
    trim_w(critW);
    lower_w(critW);

    if (!critW[0]) {
        MessageBoxW(hwnd, L"Exclusion criterion parameter cannot be null.",
                    L"Validation Error", MB_OK | MB_ICONWARNING);
        return;
    }

    char crit[512];
    WideCharToMultiByte(CP_UTF8, 0, critW, -1, crit, 512, NULL, NULL);
    for (char *p = crit; *p; ++p) *p = (char)tolower((unsigned char)*p);

    FILE *f = open_utf8(sourcePath, L"r");
    if (!f) {
        MessageBoxW(hwnd, L"Failure opening source file.",
                    L"I/O Error", MB_OK | MB_ICONERROR);
        return;
    }

    char **kept = NULL;
    size_t keptCount = 0, keptCap = 0;
    size_t removedCount = 0;
    char line[8192];

    while (fgets(line, sizeof(line), f)) {
        char *t = line;
        while (*t && isspace((unsigned char)*t)) t++;
        char *end = t + strlen(t);
        while (end > t && isspace((unsigned char)end[-1])) *--end = 0;
        if (!*t) continue;

        int removed = 0;
        char *colon = strchr(t, ':');
        if (colon) {
            size_t idlen = (size_t)(colon - t);
            char idbuf[4096];
            if (idlen >= sizeof(idbuf)) idlen = sizeof(idbuf) - 1;
            memcpy(idbuf, t, idlen);
            idbuf[idlen] = 0;

            char *id = idbuf;
            while (*id && isspace((unsigned char)*id)) id++;

            char *at = strrchr(id, '@');
            if (at) {
                char domain[4096];
                strncpy(domain, at + 1, sizeof(domain) - 1);
                domain[sizeof(domain) - 1] = 0;
                for (char *p = domain; *p; ++p)
                    *p = (char)tolower((unsigned char)*p);

                if (strstr(domain, crit)) {
                    removed = 1;
                }
            }
        }

        if (removed) {
            removedCount++;
        } else {
            if (keptCount == keptCap) {
                keptCap = keptCap ? keptCap * 2 : 64;
                kept = realloc(kept, keptCap * sizeof(char *));
            }
            kept[keptCount++] = _strdup(t);
        }
    }
    fclose(f);

    if (removedCount == 0) {
        wchar_t msg[512];
        swprintf(msg, 512,
                 L"Zero matches found for target domain: '%s'. Nothing to remove.",
                 critW);
        MessageBoxW(hwnd, msg, L"Operation Result",
                    MB_OK | MB_ICONINFORMATION);
        for (size_t i = 0; i < keptCount; i++) free(kept[i]);
        free(kept);
        return;
    }

    wchar_t dest[MAX_PATH] = L"";
    wcscpy(dest, L"cleaned_output_minus_");
    wcscat(dest, critW);
    wcscat(dest, L".txt");

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Text Files (*.txt)\0*.txt\0";
    ofn.lpstrFile = dest;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (GetSaveFileNameW(&ofn)) {
        FILE *out = open_utf8(dest, L"w");
        if (!out) {
            MessageBoxW(hwnd, L"Failure writing destination file.",
                        L"I/O Error", MB_OK | MB_ICONERROR);
            for (size_t i = 0; i < keptCount; i++) free(kept[i]);
        } else {
            for (size_t i = 0; i < keptCount; i++) {
                fprintf(out, "%s\n", kept[i]);
                free(kept[i]);
            }
            fclose(out);

            wchar_t msg[512];
            swprintf(msg, 512,
                     L"Successfully excluded %zu records.\nSaved %zu clean records to: %s",
                     removedCount, keptCount, basename_w(dest));
            MessageBoxW(hwnd, msg, L"Operation Successful",
                        MB_OK | MB_ICONINFORMATION);
        }
    } else {
        for (size_t i = 0; i < keptCount; i++) free(kept[i]);
    }
    free(kept);
}

static HFONT make_font(int size, int bold) {
    return CreateFontW(-size, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                       0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE hi = ((LPCREATESTRUCT)lp)->hInstance;
        HFONT fTitle = make_font(20, 1);
        HFONT fNorm  = make_font(14, 0);
        HFONT fBold  = make_font(14, 1);

        HWND hTitle = CreateWindowW(L"STATIC",
            L"github.com/exsarorrayzer",
            WS_CHILD | WS_VISIBLE, 20, 15, 500, 30,
            hwnd, NULL, hi, NULL);
        SendMessageW(hTitle, WM_SETFONT, (WPARAM)fTitle, TRUE);

        hBrowse = CreateWindowW(L"BUTTON", L"Select Source File",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            20, 65, 160, 32, hwnd, (HMENU)ID_BROWSE, hi, NULL);
        SendMessageW(hBrowse, WM_SETFONT, (WPARAM)fBold, TRUE);

        hStatus = CreateWindowW(L"STATIC", L"No source file selected...",
            WS_CHILD | WS_VISIBLE, 190, 72, 340, 24,
            hwnd, (HMENU)ID_STATUS, hi, NULL);
        SendMessageW(hStatus, WM_SETFONT, (WPARAM)fNorm, TRUE);

        hMetrics = CreateWindowW(L"STATIC", L"",
            WS_CHILD | WS_VISIBLE, 20, 115, 510, 24,
            hwnd, (HMENU)ID_METRICS, hi, NULL);
        SendMessageW(hMetrics, WM_SETFONT, (WPARAM)fNorm, TRUE);

        HWND hLbl = CreateWindowW(L"STATIC", L"Domain Pattern to Remove:",
            WS_CHILD | WS_VISIBLE, 20, 155, 300, 24,
            hwnd, NULL, hi, NULL);
        SendMessageW(hLbl, WM_SETFONT, (WPARAM)fNorm, TRUE);

        hCriterion = CreateWindowW(L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            20, 185, 510, 30, hwnd, (HMENU)ID_CRITERION, hi, NULL);
        SendMessageW(hCriterion, WM_SETFONT, (WPARAM)fNorm, TRUE);

        hProcess = CreateWindowW(L"BUTTON", L"Execute Exclusion & Export",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            20, 250, 510, 40, hwnd, (HMENU)ID_PROCESS, hi, NULL);
        SendMessageW(hProcess, WM_SETFONT, (WPARAM)fBold, TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_BROWSE) { on_browse(hwnd); return 0; }
        if (LOWORD(wp) == ID_PROCESS) { on_process(hwnd); return 0; }
        break;
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, RGB(226, 232, 240));
        SetBkColor(dc, RGB(34, 34, 50));
        static HBRUSH br = NULL;
        if (!br) br = CreateSolidBrush(RGB(34, 34, 50));
        return (LRESULT)br;
    }
    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, RGB(34, 34, 50));
        static HBRUSH br = NULL;
        if (!br) br = CreateSolidBrush(RGB(34, 34, 50));
        return (LRESULT)br;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show) {
    (void)hp; (void)cmd;
    InitCommonControls();

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(26, 26, 36));
    wc.lpszClassName = L"CredExcluderWnd";
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowW(L"CredExcluderWnd",
        L"Combolist Domain Cleaner",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 570, 360,
        NULL, NULL, hi, NULL);

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}
