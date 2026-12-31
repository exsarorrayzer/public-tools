#define main cli_main
#include "ip_lookup.c"
#undef main

#define WM_RESULT (WM_APP + 1)

static HWND inputBox, outputBox, button;
static int busy = 0;
static char target[256];

static void add_line(wchar_t *out, size_t cap, const wchar_t *label, const char *value)
{
    wchar_t wide[VALUE_MAX * 2];
    if (!MultiByteToWideChar(CP_UTF8, 0, value, -1, wide, VALUE_MAX * 2)) wcscpy(wide, L"-");
    size_t n = wcslen(out);
    _snwprintf(out + n, cap - n - 1, L"%ls: %ls\r\n", label, wide);
    out[cap - 1] = L'\0';
}

static DWORD WINAPI worker(LPVOID param)
{
    HWND wnd = (HWND)param;
    static char body[BODY_MAX];
    static wchar_t out[8192];
    char status[32], a[VALUE_MAX];
    out[0] = L'\0';

    if (!valid_target(target)) {
        wcscpy(out, L"Error: invalid IP or hostname.");
    } else if (!http_get(target, 10000, body, sizeof(body))) {
        wcscpy(out, L"Error: lookup failed (network or rate limit).");
    } else if (!json_get(body, "status", status, sizeof(status)) || strcmp(status, "success")) {
        add_line(out, 8192, L"Error", field(body, "message", a, "IP not found or API error"));
    } else {
        static const struct { const wchar_t *label; const char *key; } rows[] = {
            {L"IP", "query"}, {L"Country", "country"}, {L"Country code", "countryCode"},
            {L"Region", "regionName"}, {L"City", "city"}, {L"ZIP", "zip"},
            {L"Timezone", "timezone"}, {L"ISP", "isp"}, {L"Organization", "org"},
            {L"AS", "as"}, {L"Reverse DNS", "reverse"}, {L"Proxy/VPN/Tor", "proxy"},
            {L"Hosting", "hosting"}, {L"Mobile", "mobile"}
        };
        for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
            const char *v = field(body, rows[i].key, a, "-");
            if (!strcmp(v, "true")) v = "Yes";
            else if (!strcmp(v, "false")) v = "No";
            add_line(out, 8192, rows[i].label, v);
        }
    }
    PostMessageW(wnd, WM_RESULT, 0, (LPARAM)out);
    return 0;
}

static void start_lookup(HWND wnd)
{
    if (busy) return;
    char raw[256] = "";
    GetWindowTextA(inputBox, raw, sizeof(raw));
    char *start = raw + strspn(raw, " \t");
    size_t n = strlen(start);
    while (n && (start[n - 1] == ' ' || start[n - 1] == '\t')) start[--n] = '\0';
    strcpy(target, start);

    busy = 1;
    EnableWindow(button, FALSE);
    SetWindowTextW(outputBox, L"Looking up...");
    HANDLE thread = CreateThread(NULL, 0, worker, wnd, 0, NULL);
    if (thread) {
        CloseHandle(thread);
    } else {
        busy = 0;
        EnableWindow(button, TRUE);
        SetWindowTextW(outputBox, L"Error: could not start lookup.");
    }
}

static HWND control(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style,
                    int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                             parent, (HMENU)(INT_PTR)id, NULL, NULL);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return c;
}

static LRESULT CALLBACK proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        control(wnd, L"STATIC", L"IP or host (blank = yours):", 0, 12, 12, 300, 18, 0);
        inputBox = control(wnd, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                           12, 34, 330, 24, 100);
        button = control(wnd, L"BUTTON", L"Lookup", WS_TABSTOP | BS_DEFPUSHBUTTON,
                         352, 33, 90, 26, IDOK);
        outputBox = control(wnd, L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE |
                            ES_READONLY | ES_AUTOVSCROLL, 12, 70, 430, 270, 101);
        return (inputBox && button && outputBox) ? 0 : -1;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) start_lookup(wnd);
        return 0;
    case WM_RESULT:
        SetWindowTextW(outputBox, (const wchar_t *)lp);
        busy = 0;
        EnableWindow(button, TRUE);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static int run_gui(void)
{
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"IpLookupWindow";
    if (!RegisterClassW(&wc)) return 1;

    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"IP Lookup",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                               CW_USEDEFAULT, CW_USEDEFAULT, 470, 395,
                               NULL, NULL, wc.hInstance, NULL);
    if (!wnd) return 1;
    ShowWindow(wnd, SW_SHOWNORMAL);
    SetFocus(inputBox);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(wnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    DWORD ids[2];
    /* Alone on the console with no arguments: opened from Explorer. */
    if (argc == 1 && GetConsoleProcessList(ids, 2) == 1) {
        FreeConsole();
        return run_gui();
    }
    return cli_main(argc, argv);
}
