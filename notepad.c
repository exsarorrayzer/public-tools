#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <commdlg.h>
#include <stdlib.h>
#include <wchar.h>

#define MAX_FILE (32 * 1024 * 1024)
enum { ID_NEW = 100, ID_OPEN, ID_SAVE, ID_SAVEAS, ID_EXIT, ID_FIND, ID_NEXT, ID_FONT, ID_ALL };

static HWND hMain, hEdit, hGutter, hFind;
static HFONT hFont;
static LOGFONTW lf;
static WNDPROC oldEdit;
static WCHAR path[MAX_PATH], findText[256];
static FINDREPLACEW fr;
static UINT findMsg;
static int lineH = 16, charW = 8, gutterW = 40, lastFirst = -1, lastCount = -1;
static BOOL useLF = FALSE, useBOM = FALSE;

static void Error(const WCHAR *what)
{
    WCHAR msg[512];
    DWORD code = GetLastError();
    swprintf(msg, 512, L"%ls (hata kodu: %lu)", what, code);
    MessageBoxW(hMain, msg, L"Notepad", MB_ICONERROR);
}

static void Title(void)
{
    WCHAR t[MAX_PATH + 32];
    swprintf(t, MAX_PATH + 32, L"%ls%ls - Notepad",
             SendMessageW(hEdit, EM_GETMODIFY, 0, 0) ? L"*" : L"",
             path[0] ? path : L"Adsız");
    SetWindowTextW(hMain, t);
}

static void Layout(void)
{
    RECT r;
    int digits = 1, n = (int)SendMessageW(hEdit, EM_GETLINECOUNT, 0, 0);
    while (n >= 10) { n /= 10; digits++; }
    gutterW = (digits < 3 ? 3 : digits) * charW + 12;
    GetClientRect(hMain, &r);
    MoveWindow(hGutter, 0, 0, gutterW, r.bottom, TRUE);
    MoveWindow(hEdit, gutterW, 0, r.right - gutterW, r.bottom, TRUE);
    InvalidateRect(hGutter, NULL, TRUE);
}

/* Kaydırma veya satır sayısı değişince numaraları yeniler. */
static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    LRESULT res = CallWindowProcW(oldEdit, h, m, w, l);
    int first = (int)CallWindowProcW(oldEdit, h, EM_GETFIRSTVISIBLELINE, 0, 0);
    int count = (int)CallWindowProcW(oldEdit, h, EM_GETLINECOUNT, 0, 0);
    if (first != lastFirst || count != lastCount) {
        BOOL resize = count != lastCount;
        lastFirst = first;
        lastCount = count;
        if (resize) Layout();
        else InvalidateRect(hGutter, NULL, TRUE);
    }
    return res;
}

static LRESULT CALLBACK GutterProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m != WM_PAINT) return DefWindowProcW(h, m, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r, er;
    GetClientRect(h, &r);
    SendMessageW(hEdit, EM_GETRECT, 0, (LPARAM)&er);
    HGDIOBJ old = SelectObject(dc, hFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(120, 120, 120));
    int first = (int)SendMessageW(hEdit, EM_GETFIRSTVISIBLELINE, 0, 0);
    int count = (int)SendMessageW(hEdit, EM_GETLINECOUNT, 0, 0);
    for (int i = first, y = er.top; i < count && y < r.bottom; i++, y += lineH) {
        WCHAR num[16];
        int len = swprintf(num, 16, L"%d", i + 1);
        RECT line = { 0, y, r.right - 6, y + lineH };
        DrawTextW(dc, num, len, &line, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(dc, old);
    EndPaint(h, &ps);
    return 0;
}

static void ApplyFont(void)
{
    HFONT f = CreateFontIndirectW(&lf);
    if (!f) { Error(L"Font oluşturulamadı"); return; }
    SendMessageW(hEdit, WM_SETFONT, (WPARAM)f, TRUE);
    if (hFont) DeleteObject(hFont);
    hFont = f;
    HDC dc = GetDC(hEdit);
    HGDIOBJ old = SelectObject(dc, f);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SIZE s;
    GetTextExtentPoint32W(dc, L"9", 1, &s);
    lineH = tm.tmHeight;
    charW = s.cx;
    SelectObject(dc, old);
    ReleaseDC(hEdit, dc);
    Layout();
}

static BOOL WriteTo(const WCHAR *target)
{
    int len = GetWindowTextLengthW(hEdit);
    WCHAR *text = malloc((len + 1) * sizeof(WCHAR));
    if (!text) { Error(L"Bellek yetersiz"); return FALSE; }
    len = GetWindowTextW(hEdit, text, len + 1);
    if (useLF) {
        int j = 0;
        for (int i = 0; i < len; i++)
            if (!(text[i] == L'\r' && text[i + 1] == L'\n')) text[j++] = text[i];
        len = j;
    }
    int bytes = len ? WideCharToMultiByte(CP_UTF8, 0, text, len, NULL, 0, NULL, NULL) : 0;
    char *out = malloc(bytes + 1);
    if (!out) { free(text); Error(L"Bellek yetersiz"); return FALSE; }
    if (len) WideCharToMultiByte(CP_UTF8, 0, text, len, out, bytes, NULL, NULL);
    free(text);

    /* Önce geçici dosyaya yaz: hata olursa asıl dosya bozulmaz. */
    WCHAR dir[MAX_PATH], tmp[MAX_PATH];
    wcscpy(dir, target);
    WCHAR *slash = wcsrchr(dir, L'\\');
    if (slash) slash[1] = 0; else wcscpy(dir, L".");
    if (!GetTempFileNameW(dir, L"np", 0, tmp)) {
        Error(L"Geçici dosya oluşturulamadı"); free(out); return FALSE;
    }
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ok = f != INVALID_HANDLE_VALUE;
    DWORD n;
    if (ok && useBOM) ok = WriteFile(f, "\xEF\xBB\xBF", 3, &n, NULL) && n == 3;
    if (ok) ok = WriteFile(f, out, bytes, &n, NULL) && n == (DWORD)bytes;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(out);
    if (ok) {
        if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES)
            ok = ReplaceFileW(target, tmp, NULL, 0, NULL, NULL);
        else
            ok = MoveFileExW(tmp, target, MOVEFILE_WRITE_THROUGH);
    }
    if (!ok) { Error(L"Dosya kaydedilemedi"); DeleteFileW(tmp); }
    return ok;
}

static BOOL Pick(WCHAR *file, BOOL save)
{
    OPENFILENAMEW o = { sizeof(o) };
    o.hwndOwner = hMain;
    o.lpstrFilter = L"Metin (*.txt)\0*.txt\0Tüm dosyalar\0*.*\0";
    o.nFilterIndex = 2;
    o.lpstrFile = file;
    o.nMaxFile = MAX_PATH;
    o.Flags = OFN_HIDEREADONLY | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
}

static BOOL Save(BOOL saveAs)
{
    WCHAR target[MAX_PATH];
    wcscpy(target, path);
    if ((saveAs || !path[0]) && !Pick(target, TRUE)) return FALSE;
    if (!WriteTo(target)) return FALSE;
    wcscpy(path, target);
    SendMessageW(hEdit, EM_SETMODIFY, FALSE, 0);
    Title();
    return TRUE;
}

static BOOL Confirm(void)
{
    if (!SendMessageW(hEdit, EM_GETMODIFY, 0, 0)) return TRUE;
    int a = MessageBoxW(hMain, L"Değişiklikler kaydedilsin mi?", L"Notepad", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (a == IDYES) return Save(FALSE);
    return a == IDNO;
}

static void Load(const WCHAR *file)
{
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { Error(L"Dosya açılamadı"); return; }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart > MAX_FILE) {
        CloseHandle(f);
        MessageBoxW(hMain, L"Dosya 32 MB'tan büyük veya okunamıyor.", L"Notepad", MB_ICONERROR);
        return;
    }
    DWORD n = 0, len = (DWORD)size.QuadPart;
    char *raw = malloc(len + 1);
    BOOL ok = raw && ReadFile(f, raw, len, &n, NULL) && n == len;
    CloseHandle(f);
    if (!ok) { free(raw); Error(L"Dosya okunamadı"); return; }
    if (memchr(raw, 0, len)) {
        free(raw);
        MessageBoxW(hMain, L"İkili veya UTF-16 dosyalar desteklenmiyor.", L"Notepad", MB_ICONWARNING);
        return;
    }
    BOOL bom = len >= 3 && !memcmp(raw, "\xEF\xBB\xBF", 3);
    char *src = raw + (bom ? 3 : 0);
    int srcLen = (int)len - (bom ? 3 : 0), wlen = 0;
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (srcLen) {
        wlen = MultiByteToWideChar(cp, flags, src, srcLen, NULL, 0);
        if (!wlen) { cp = CP_ACP; flags = 0; wlen = MultiByteToWideChar(cp, flags, src, srcLen, NULL, 0); }
    }
    WCHAR *w = malloc((wlen + 1) * sizeof(WCHAR));
    WCHAR *text = malloc((2 * (size_t)wlen + 1) * sizeof(WCHAR));
    if (!w || !text) { free(raw); free(w); free(text); Error(L"Bellek yetersiz"); return; }
    if (wlen) MultiByteToWideChar(cp, flags, src, srcLen, w, wlen);
    int j = 0;
    BOOL lfOnly = FALSE;
    for (int i = 0; i < wlen; i++) {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) { text[j++] = L'\r'; lfOnly = TRUE; }
        text[j++] = w[i];
    }
    text[j] = 0;
    SetWindowTextW(hEdit, text);
    free(raw); free(w); free(text);
    useLF = lfOnly;
    useBOM = bom;
    wcscpy(path, file);
    SendMessageW(hEdit, EM_SETMODIFY, FALSE, 0);
    Title();
}

static void Select(int start, int end)
{
    SendMessageW(hEdit, EM_SETSEL, start, end);
    SendMessageW(hEdit, EM_SCROLLCARET, 0, 0);
}

/* ":25" -> 25. satıra git, diğer her şey metin araması. */
static void FindNext(DWORD flags)
{
    if (!findText[0]) return;
    if (findText[0] == L':') {
        WCHAR *end;
        long line = wcstol(findText + 1, &end, 10);
        if (end != findText + 1 && !*end) {
            int start = line > 0 ? (int)SendMessageW(hEdit, EM_LINEINDEX, line - 1, 0) : -1;
            if (start < 0) { MessageBoxW(hMain, L"Böyle bir satır yok.", L"Bul", MB_OK); return; }
            int n = (int)SendMessageW(hEdit, EM_LINELENGTH, start, 0);
            Select(start, start + n);
            return;
        }
    }
    int len = GetWindowTextLengthW(hEdit), n = (int)wcslen(findText);
    WCHAR *text = malloc((len + 1) * sizeof(WCHAR));
    if (!text) { Error(L"Bellek yetersiz"); return; }
    len = GetWindowTextW(hEdit, text, len + 1);
    DWORD s, e;
    SendMessageW(hEdit, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
    int slots = len - n + 1, found = -1;
    BOOL down = (flags & FR_DOWN) != 0;
    int from = down ? (int)e : (int)s - 1;
    for (int k = 0; slots > 0 && k < slots; k++) {
        int i = ((down ? from + k : from - k) % slots + slots) % slots;
        if (CompareStringOrdinal(text + i, n, findText, n, !(flags & FR_MATCHCASE)) == CSTR_EQUAL) {
            found = i;
            break;
        }
    }
    free(text);
    if (found < 0) MessageBoxW(hFind ? hFind : hMain, L"Bulunamadı.", L"Bul", MB_OK);
    else Select(found, found + n);
}

static void ShowFind(void)
{
    if (hFind) { SetFocus(hFind); return; }
    fr.lStructSize = sizeof(fr);
    fr.hwndOwner = hMain;
    fr.lpstrFindWhat = findText;
    fr.wFindWhatLen = 256;
    fr.Flags = (fr.Flags & FR_MATCHCASE) | FR_DOWN | FR_HIDEWHOLEWORD;
    hFind = FindTextW(&fr);
    if (!hFind) Error(L"Bul penceresi açılamadı");
}

static LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == findMsg) {
        FINDREPLACEW *p = (FINDREPLACEW *)l;
        if (p->Flags & FR_DIALOGTERM) hFind = NULL;
        else if (p->Flags & FR_FINDNEXT) FindNext(p->Flags);
        return 0;
    }
    switch (m) {
    case WM_SIZE: if (hEdit) Layout(); return 0;
    case WM_SETFOCUS: SetFocus(hEdit); return 0;
    case WM_COMMAND:
        if ((HWND)l == hEdit) {
            if (HIWORD(w) == EN_CHANGE) Title();
            if (HIWORD(w) == EN_ERRSPACE || HIWORD(w) == EN_MAXTEXT)
                MessageBoxW(h, L"Metin sınırına ulaşıldı.", L"Notepad", MB_ICONWARNING);
            return 0;
        }
        switch (LOWORD(w)) {
        case ID_NEW:
            if (Confirm()) {
                path[0] = 0; useLF = useBOM = FALSE;
                SetWindowTextW(hEdit, L"");
                SendMessageW(hEdit, EM_SETMODIFY, FALSE, 0);
                Title();
            }
            break;
        case ID_OPEN: {
            WCHAR file[MAX_PATH] = L"";
            if (Confirm() && Pick(file, FALSE)) Load(file);
            break;
        }
        case ID_SAVE: Save(FALSE); break;
        case ID_SAVEAS: Save(TRUE); break;
        case ID_EXIT: SendMessageW(h, WM_CLOSE, 0, 0); break;
        case ID_FIND: ShowFind(); break;
        case ID_NEXT: if (findText[0]) FindNext(fr.Flags); else ShowFind(); break;
        case ID_ALL: SendMessageW(hEdit, EM_SETSEL, 0, -1); break;
        case ID_FONT: {
            LOGFONTW pick = lf;
            CHOOSEFONTW c = { sizeof(c) };
            c.hwndOwner = h;
            c.lpLogFont = &pick;
            c.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS;
            if (ChooseFontW(&c)) { lf = pick; ApplyFont(); }
            break;
        }
        }
        return 0;
    case WM_CLOSE: if (Confirm()) DestroyWindow(h); return 0;
    case WM_QUERYENDSESSION: return Confirm();
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd;
    WNDCLASSW wc = { 0 };
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.lpfnWndProc = MainProc;
    wc.lpszClassName = L"NovaPad";
    if (!RegisterClassW(&wc)) return 1;
    wc.lpfnWndProc = GutterProc;
    wc.lpszClassName = L"NovaGutter";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    if (!RegisterClassW(&wc)) return 1;

    HMENU menu = CreateMenu(), file = CreatePopupMenu(), edit = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, ID_NEW, L"Yeni\tCtrl+N");
    AppendMenuW(file, MF_STRING, ID_OPEN, L"Aç...\tCtrl+O");
    AppendMenuW(file, MF_STRING, ID_SAVE, L"Kaydet\tCtrl+S");
    AppendMenuW(file, MF_STRING, ID_SAVEAS, L"Farklı Kaydet...\tCtrl+Shift+S");
    AppendMenuW(file, MF_STRING, ID_EXIT, L"Çıkış");
    AppendMenuW(edit, MF_STRING, ID_FIND, L"Bul / Satıra git (:no)\tCtrl+F");
    AppendMenuW(edit, MF_STRING, ID_NEXT, L"Sonrakini Bul\tF3");
    AppendMenuW(edit, MF_STRING, ID_ALL, L"Tümünü Seç\tCtrl+A");
    AppendMenuW(edit, MF_STRING, ID_FONT, L"Font...");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)file, L"Dosya");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)edit, L"Düzen");

    findMsg = RegisterWindowMessageW(FINDMSGSTRINGW);
    hMain = CreateWindowW(L"NovaPad", L"Notepad", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                          CW_USEDEFAULT, CW_USEDEFAULT, 900, 600, NULL, menu, hi, NULL);
    if (!hMain) return 1;
    hGutter = CreateWindowW(L"NovaGutter", NULL, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hMain, NULL, hi, NULL);
    hEdit = CreateWindowExW(0, L"EDIT", NULL,
                            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                            ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL,
                            0, 0, 0, 0, hMain, NULL, hi, NULL);
    if (!hGutter || !hEdit) { Error(L"Pencere oluşturulamadı"); return 1; }
    SendMessageW(hEdit, EM_SETLIMITTEXT, 2 * MAX_FILE, 0);
    oldEdit = (WNDPROC)SetWindowLongPtrW(hEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);

    HDC dc = GetDC(hMain);
    lf.lfHeight = -MulDiv(11, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(hMain, dc);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, L"Consolas");
    ApplyFont();
    Title();
    ShowWindow(hMain, show);

    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) {
        WCHAR full[MAX_PATH];
        DWORD n = GetFullPathNameW(argv[1], MAX_PATH, full, NULL);
        if (n && n < MAX_PATH) Load(full);
    }
    if (argv) LocalFree(argv);

    ACCEL keys[] = {
        { FCONTROL | FVIRTKEY, 'N', ID_NEW }, { FCONTROL | FVIRTKEY, 'O', ID_OPEN },
        { FCONTROL | FVIRTKEY, 'S', ID_SAVE }, { FCONTROL | FSHIFT | FVIRTKEY, 'S', ID_SAVEAS },
        { FCONTROL | FVIRTKEY, 'F', ID_FIND }, { FVIRTKEY, VK_F3, ID_NEXT },
        { FCONTROL | FVIRTKEY, 'A', ID_ALL }
    };
    HACCEL acc = CreateAcceleratorTableW(keys, sizeof(keys) / sizeof(keys[0]));

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (hFind && IsDialogMessageW(hFind, &msg)) continue;
        if (TranslateAcceleratorW(hMain, acc, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyAcceleratorTable(acc);
    DeleteObject(hFont);
    return (int)msg.wParam;
}
