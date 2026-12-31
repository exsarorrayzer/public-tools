#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BODY_MAX 16384
#define VALUE_MAX 512

static int debugMode = 0;
static FILE *logFile = NULL;

static void logmsg(const char *level, const char *msg, unsigned long code)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    FILE *out[2] = { debugMode ? stderr : NULL, logFile };
    for (int i = 0; i < 2; i++) {
        if (!out[i]) continue;
        fprintf(out[i], "%04u-%02u-%02u %02u:%02u:%02u [%s] %s (code %lu)\n",
                t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, level, msg, code);
        fflush(out[i]);
    }
}

static int valid_target(const char *s)
{
    size_t n = strlen(s);
    if (n > 253) return 0;
    return strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-_") == n;
}

static int http_get(const char *target, int timeoutMs, char *body, size_t cap)
{
    wchar_t path[384], wtarget[256];
    if (!MultiByteToWideChar(CP_UTF8, 0, target, -1, wtarget, 256)) return 0;
    _snwprintf(path, 383, L"/json/%ls?fields=66846719", wtarget);
    path[383] = L'\0';

    HINTERNET s = NULL, c = NULL, r = NULL;
    int ok = 0;
    DWORD status = 0, size = sizeof(status), got = 0;
    size_t used = 0;

    s = WinHttpOpen(L"ip_lookup/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) goto done;
    WinHttpSetTimeouts(s, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    c = WinHttpConnect(s, L"ip-api.com", INTERNET_DEFAULT_HTTP_PORT, 0);
    if (!c) goto done;
    r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!r) goto done;
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) goto done;
    if (!WinHttpReceiveResponse(r, NULL)) goto done;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                             WINHTTP_NO_HEADER_INDEX)) goto done;
    if (status != 200) {
        fprintf(stderr, status == 429 ? "Error: rate limit reached, wait a minute.\n"
                                      : "Error: server returned an HTTP error.\n");
        logmsg("ERROR", "HTTP status", status);
        goto done;
    }
    for (;;) {
        if (used >= cap - 1) { logmsg("ERROR", "Response too large", 0); goto done; }
        if (!WinHttpReadData(r, body + used, (DWORD)(cap - 1 - used), &got)) goto done;
        if (got == 0) break;
        used += got;
    }
    body[used] = '\0';
    ok = 1;
done:
    if (!ok) logmsg("ERROR", "Request failed", GetLastError());
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return ok;
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int hex4(const char *p, unsigned *out)
{
    char tmp[5] = {0};
    for (int i = 0; i < 4; i++) {
        if (!p[i] || !strchr("0123456789abcdefABCDEF", p[i])) return 0;
        tmp[i] = p[i];
    }
    *out = (unsigned)strtoul(tmp, NULL, 16);
    return 1;
}

static void put(char *out, size_t cap, size_t *n, unsigned cp)
{
    unsigned char b[4];
    int len;
    if (cp < 32 || (cp >= 127 && cp < 160)) cp = ' ';
    if (cp < 0x80) { b[0] = (unsigned char)cp; len = 1; }
    else if (cp < 0x800) { b[0] = 0xC0 | (cp >> 6); b[1] = 0x80 | (cp & 63); len = 2; }
    else if (cp < 0x10000) {
        b[0] = 0xE0 | (cp >> 12); b[1] = 0x80 | ((cp >> 6) & 63); b[2] = 0x80 | (cp & 63); len = 3;
    } else {
        b[0] = 0xF0 | (cp >> 18); b[1] = 0x80 | ((cp >> 12) & 63);
        b[2] = 0x80 | ((cp >> 6) & 63); b[3] = 0x80 | (cp & 63); len = 4;
    }
    if (*n + len < cap) { memcpy(out + *n, b, len); *n += len; }
}

static const char *read_string(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    if (*p++ != '"') return NULL;
    while (*p && *p != '"') {
        if (*p != '\\') {
            unsigned char ch = (unsigned char)*p++;
            if (ch < 32 || ch == 127) ch = ' ';
            if (n + 1 < cap) out[n++] = (char)ch;
            continue;
        }
        p++;
        if (!*p) return NULL;
        if (*p == 'u') {
            unsigned cp, lo;
            if (!hex4(p + 1, &cp)) return NULL;
            p += 5;
            if (cp >= 0xD800 && cp < 0xDC00 && p[0] == '\\' && p[1] == 'u' &&
                hex4(p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                p += 6;
            }
            put(out, cap, &n, cp);
        } else {
            put(out, cap, &n, strchr("bfnrt", *p) ? ' ' : (unsigned char)*p);
            p++;
        }
    }
    out[n] = '\0';
    return *p == '"' ? p + 1 : NULL;
}

/* Reads one value from the flat object ip-api returns. */
static int json_get(const char *json, const char *key, char *out, size_t cap)
{
    char name[64];
    const char *p = skip_ws(json);
    if (*p++ != '{') return 0;
    for (;;) {
        p = read_string(skip_ws(p), name, sizeof(name));
        if (!p) return 0;
        p = skip_ws(p);
        if (*p++ != ':') return 0;
        p = skip_ws(p);
        if (*p == '"') {
            p = read_string(p, out, cap);
            if (!p) return 0;
        } else {
            size_t len = strcspn(p, ",}");
            size_t copy = len < cap - 1 ? len : cap - 1;
            memcpy(out, p, copy);
            out[copy] = '\0';
            p += len;
        }
        if (strcmp(name, key) == 0) return 1;
        p = skip_ws(p);
        if (*p++ != ',') return 0;
    }
}

static const char *field(const char *json, const char *key, char *buf, const char *fallback)
{
    return json_get(json, key, buf, VALUE_MAX) && buf[0] ? buf : fallback;
}

static void row(const char *color, const char *label, const char *value)
{
    printf("%s%s:%s %s\n", color, label, *color ? "\x1b[0m" : "", value);
}

static void report(const char *j, int color)
{
    const char *y = color ? "\x1b[1;33m" : "";
    const char *m = color ? "\x1b[95m" : "";
    const char *z = color ? "\x1b[0m" : "";
    char a[VALUE_MAX], b[VALUE_MAX], line[VALUE_MAX * 2 + 8];

    printf("%s========== IP LOOKUP RESULTS ==========%s\n", m, z);
    row(y, "🌍 IP", field(j, "query", a, "-"));
    snprintf(line, sizeof(line), "%s (%s)", field(j, "country", a, "-"),
             field(j, "countryCode", b, "-"));
    row(y, "🏙️ Country", line);
    snprintf(line, sizeof(line), "%s - %s", field(j, "regionName", a, "-"),
             field(j, "region", b, "-"));
    row(y, "🗺️ Region", line);
    row(y, "🏠 City", field(j, "city", a, "-"));
    row(y, "🧭 ZIP Code", field(j, "zip", a, "-"));
    row(y, "⏰ Timezone", field(j, "timezone", a, "-"));
    row(y, "⚡ ISP", field(j, "isp", a, "-"));
    row(y, "💻 Organization", field(j, "org", a, "-"));
    row(y, "📡 AS (Autonomous System)", field(j, "as", a, "-"));
    row(y, "🔐 Proxy/VPN/Tor", strcmp(field(j, "proxy", a, ""), "true") ? "❌" : "✅");
    row(y, "🖥️ Hosting/Data center", strcmp(field(j, "hosting", a, ""), "true") ? "❌" : "✅");
    row(y, "🧠 Reverse DNS", field(j, "reverse", a, "None"));
    row(y, "📱 Mobile Connection", strcmp(field(j, "mobile", a, ""), "true") ? "❌" : "✅");
    printf("%s=======================================%s\n", m, z);
}

static int usage(int rc)
{
    puts("Usage: ip_lookup [ip|host] [--json] [--debug] [--log FILE] [--timeout SECONDS]");
    return rc;
}

int main(int argc, char **argv)
{
    static char body[BODY_MAX];
    char input[256] = "", status[32], message[VALUE_MAX];
    const char *target = NULL;
    int raw = 0, timeout = 10, rc = 1;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help")) return usage(0);
        else if (!strcmp(argv[i], "--json")) raw = 1;
        else if (!strcmp(argv[i], "--debug")) debugMode = 1;
        else if (!strcmp(argv[i], "--log") && i + 1 < argc && !logFile) {
            logFile = fopen(argv[++i], "a");
            if (!logFile) { perror("Cannot open log file"); return 2; }
        } else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) {
            timeout = atoi(argv[++i]);
            if (timeout < 1 || timeout > 300) return usage(2);
        } else if (argv[i][0] != '-' && !target) target = argv[i];
        else return usage(2);
    }

    SetConsoleOutputCP(CP_UTF8);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    int color = GetConsoleMode(h, &mode) &&
                SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);

    if (!target) {
        fprintf(stderr, "Enter IP or leave blank (for your IP): ");
        if (fgets(input, sizeof(input), stdin)) input[strcspn(input, "\r\n")] = '\0';
        char *start = input + strspn(input, " \t");
        size_t n = strlen(start);
        while (n && (start[n - 1] == ' ' || start[n - 1] == '\t')) start[--n] = '\0';
        target = start;
    }

    if (!valid_target(target)) {
        fprintf(stderr, "Error: invalid IP or hostname.\n");
    } else if (!http_get(target, timeout * 1000, body, sizeof(body))) {
        fprintf(stderr, "Error: lookup failed. Use --debug for details.\n");
    } else if (!json_get(body, "status", status, sizeof(status)) || strcmp(status, "success")) {
        fprintf(stderr, "Error: %s\n", field(body, "message", message, "IP not found or API error"));
        logmsg("ERROR", "API reported failure", 0);
    } else {
        if (raw) puts(body);
        else report(body, color);
        logmsg("INFO", "Lookup succeeded", 0);
        rc = 0;
    }
    if (logFile) fclose(logFile);
    return rc;
}
