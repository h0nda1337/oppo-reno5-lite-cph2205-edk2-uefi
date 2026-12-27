/* SPDX-License-Identifier: BSD-2-Clause
 * OPPO WinPE 43 / 44. Standalone ARM64 user-mode probe. No device or disk I/O.
 * Keep a visible console stripe separate from the GDI window and the title.
 */
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

enum { Reboot = 43, RunVer = 44, Prompt = 45, WaitSeconds = 120 };
typedef struct { WCHAR chars[192]; UINT used; } LINE;
static LINE title, version, init, total, available, geometry, cells, input, drives, action;
static ULONGLONG deadline;
static UINT secondsLeft, cellResult;
static BOOL keyRequested, haveMemory;
#ifdef OPPO_PE44
static LINE pages;
#define PROBE_LABEL L"PE44"
#else
static HFONT normalFont, largeFont;
#endif
static int unit;

static void add(LINE *line, const WCHAR *s)
{
    while (*s && line->used + 1 < ARRAYSIZE(line->chars))
        line->chars[line->used++] = *s++;
    line->chars[line->used] = 0;
}

static void number(LINE *line, ULONGLONG n)
{
    WCHAR digits[22];
    UINT i = ARRAYSIZE(digits) - 1;
    digits[i] = 0;
    do {
        digits[--i] = (WCHAR)(L'0' + n % 10);
        n /= 10;
    } while (n);
    add(line, &digits[i]);
}

static BOOL readValue(LINE *line, const WCHAR *name)
{
    WCHAR s[96];
    DWORD count = GetEnvironmentVariableW(name, s, ARRAYSIZE(s));
    if (count == 0 || count >= ARRAYSIZE(s)) return FALSE;
    add(line, s);
    return TRUE;
}

static BOOL sameRect(const SMALL_RECT *a, const SMALL_RECT *b)
{
    return a->Top == b->Top && a->Bottom == b->Bottom &&
           a->Left == b->Left && a->Right == b->Right;
}

/* This checks the actual console buffer. A matching string is not evidence
 * of visible pixels. The observer must look for the blue/white stripe. */
static UINT checkCells(HANDLE out)
{
#ifdef OPPO_PE44
    static const WCHAR marker[] = L" PE44  /  WINPE CONSOLE  /  Aa 09 ";
#else
    static const WCHAR marker[] = L" PE43  /  WINPE CONSOLE  /  Aa 09 ";
#endif
    enum { N = ARRAYSIZE(marker) - 1 };
    CHAR_INFO put[N], got[N];
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (out == INVALID_HANDLE_VALUE) return 10;
    if (!GetConsoleScreenBufferInfo(out, &info)) return 11;
    SHORT x = info.srWindow.Left;
    SHORT y = info.dwCursorPosition.Y;
    if (y < info.srWindow.Top || y >= info.srWindow.Bottom ||
        info.srWindow.Right - x + 1 < N) return 12;
    SMALL_RECT rect = { x, y, (SHORT)(x + N - 1), y };
    SMALL_RECT area = rect;
    COORD shape = { N, 1 }, zero = { 0, 0 }, next = { x, (SHORT)(y + 1) };
    for (UINT i = 0; i < N; ++i) {
        put[i].Char.UnicodeChar = marker[i];
        put[i].Attributes = (i < 6 ? 0xf0 : 0x1f);
    }
    if (!WriteConsoleOutputW(out, put, shape, zero, &area)) return 13;
    if (!sameRect(&area, &rect)) return 14;
    if (!ReadConsoleOutputW(out, got, shape, zero, &area)) return 15;
    if (!sameRect(&area, &rect)) return 16;
    for (UINT i = 0; i < N; ++i) {
        if (put[i].Char.UnicodeChar != got[i].Char.UnicodeChar) return 17;
        if (put[i].Attributes != got[i].Attributes) return 18;
    }
    return SetConsoleCursorPosition(out, next) ? 0 : 19;
}

static void snapshot(void)
{
    SYSTEM_INFO sys;
    MEMORYSTATUSEX mem;
    LINE key = {0};
    GetSystemInfo(&sys);
    mem.dwLength = sizeof(mem);
    haveMemory = GlobalMemoryStatusEx(&mem);
#ifdef OPPO_PE44
    // Keep the RAM count clear of the camera cutout.
    add(&title, PROBE_LABEL L"   WINPE ARM64       ");
#else
    add(&title, L"PE43  ");
#endif
    if (haveMemory) {
        number(&total, mem.ullTotalPhys / 1048576);
        add(&total, L" MiB");
        number(&available, mem.ullAvailPhys / 1024);
        add(&available, L" KiB disponibles");
        add(&title, L"RAM=");
        number(&title, mem.ullTotalPhys / 1024);
        add(&title, L" KiB ");
        number(&geometry, mem.ullTotalPhys / 1024);
        add(&geometry, L" KiB totales   ");
    } else {
        add(&title, L"RAM=? ");
        add(&total, L"Sin lectura");
        add(&available, L"GlobalMemoryStatusEx fallo");
    }
#ifdef OPPO_PE44
    add(&pages, L"PAGINA ");
    number(&pages, sys.dwPageSize);
    add(&pages, L" B    CPU ");
    number(&pages, sys.dwNumberOfProcessors);
#else
    number(&geometry, sys.dwPageSize);
    add(&geometry, L" B/pag   CPU ");
    number(&geometry, sys.dwNumberOfProcessors);
#endif
    add(&title, L"P=");
    number(&title, sys.dwPageSize);
    add(&init, L"WPEINIT=");
    if (!readValue(&init, L"OPPO_INIT")) add(&init, L"?");
    if (!readValue(&version, L"OPPO_VER")) add(&version, L"VER ?");
    keyRequested = readValue(&key, L"OPPO_KEY") && key.used == 1 && key.chars[0] == L'V';
    add(&title, L" ");
    add(&title, init.chars);
    add(&title, L" CELLS...");
    SetConsoleTitleW(title.chars);
    title.used -= 3;
    HANDLE out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
    cellResult = checkCells(out);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    add(&title, L"=");
    number(&title, cellResult);
    add(&title, keyRequested ? L" KEY V " : L" AUTO ");
    add(&title, version.chars);
    SetConsoleTitleW(title.chars);
#ifdef OPPO_PE44
    add(&cells, cellResult == 0 ? L"CELDAS OK" : L"CELDAS ERR ");
#else
    add(&cells, cellResult == 0 ? L"Celdas verificadas" : L"Error de consola ");
#endif
    if (cellResult) number(&cells, cellResult);
    add(&action, keyRequested ? L"Tecla V recibida   /   ver" : L"Inicio automatico   /   ver");
    DWORD masks = GetLogicalDrives();
    add(&drives, L"Unidades ");
    if (!masks) add(&drives, L"?");
    for (UINT i = 0; i < 26; ++i) {
        if (masks & (1UL << i)) {
            WCHAR text[] = { (WCHAR)(L'A' + i), L':', L' ', 0 };
            add(&drives, text);
        }
    }
}

static void devices(void)
{
    static RAWINPUTDEVICELIST list[96];
    UINT n = ARRAYSIZE(list), count = 0;
    UINT got = GetRawInputDeviceList(list, &n, sizeof(list[0]));
    input.used = 0;
    add(&input, L"Teclados ");
    if (got == (UINT)-1 || got > ARRAYSIZE(list)) {
        add(&input, L"?");
        return;
    }
    for (UINT i = 0; i < got; ++i)
        if (list[i].dwType == RIM_TYPEKEYBOARD) ++count;
    number(&input, count);
#ifdef OPPO_PE44
    add(&input, L"    RAW ");
#else
    add(&input, L"    Raw Input ");
#endif
    number(&input, got);
}

#ifdef OPPO_PE44
#include "Panel44.h"
#else
static HFONT makeFont(int height, int weight)
{
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
}

static void label(HDC dc, RECT r, int row, COLORREF color, BOOL big, const WCHAR *text)
{
    r.left += unit;
    r.right -= unit;
    r.top += row * unit / 4;
    SetTextColor(dc, color);
    HGDIOBJ old = SelectObject(dc, big ? largeFont : normalFont);
    DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (old) SelectObject(dc, old);
}

static void draw(HWND wnd)
{
    const COLORREF white = RGB(241, 246, 249), green = RGB(108, 241, 192);
    const COLORREF muted = RGB(173, 200, 218), amber = RGB(255, 190, 108);
    PAINTSTRUCT ps;
    RECT r;
    HDC dc = BeginPaint(wnd, &ps);
    GetClientRect(wnd, &r);
    SetDCBrushColor(dc, RGB(15, 27, 41));
    FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(DC_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    label(dc, r, 3, green, FALSE, L"WINPE ARM64                    OPPO / 43");
    label(dc, r, 10, muted, FALSE, L"Memoria fisica de Windows");
    label(dc, r, 14, haveMemory ? white : amber, TRUE, total.chars);
    label(dc, r, 22, white, FALSE, geometry.chars);
    label(dc, r, 27, muted, FALSE, available.chars);
    label(dc, r, 34, white, FALSE, init.chars);
    label(dc, r, 39, cellResult ? amber : white, FALSE, cells.chars);
    label(dc, r, 44, white, FALSE, input.chars);
    label(dc, r, 49, white, FALSE, drives.chars);
    label(dc, r, 56, keyRequested ? green : muted, FALSE, action.chars);
    label(dc, r, 61, white, FALSE, version.chars);
    label(dc, r, 68, green, FALSE, L"V   Ejecutar ver     F2   Ir a CMD");
    LINE timer = {0};
    add(&timer, L"Reinicio solicitado en ");
    number(&timer, secondsLeft);
    add(&timer, L" s");
    label(dc, r, 73, muted, FALSE, timer.chars);
    EndPaint(wnd, &ps);
}
#endif

static LRESULT CALLBACK panel(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT:
        draw(wnd);
        return 0;
    case WM_KEYDOWN:
        if (!(lp & (1L << 30))) {
            if (wp == 'V') PostQuitMessage(RunVer);
            if (wp == VK_F2) PostQuitMessage(Prompt);
        }
        return 0;
    case WM_TIMER: {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            PostQuitMessage(Reboot);
            return 0;
        }
        secondsLeft = (UINT)((deadline - now + 999) / 1000);
#ifdef OPPO_PE44
        refresh(wnd);
#else
        if (secondsLeft % 5 == 0) devices();
        InvalidateRect(wnd, NULL, FALSE);
#endif
        return 0;
    }
    case WM_CLOSE:
        PostQuitMessage(Prompt);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

/* Exit codes are requests to Startnet. The only program launched in response
 * to a key is a fixed batch subroutine. Input never becomes command text. */
static UINT run(void)
{
    WNDCLASSW wc = {0};
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w < 400 || h < 360) return 30;
#ifdef OPPO_PE44
    unit = min(w / PanelWidth, (h - 40) / PanelHeight);
    if (unit < 1) return 31;
    int pw = unit * PanelWidth, ph = unit * PanelHeight;
#else
    unit = min(w / 26, h / 25);
    int pw = min(w, unit * 29), ph = unit * 20;
    normalFont = makeFont(unit, FW_NORMAL);
    largeFont = makeFont(2 * unit, FW_BOLD);
    if (!normalFont || !largeFont) return 31;
#endif
    wc.lpfnWndProc = panel;
    wc.hInstance = GetModuleHandleW(NULL);
#ifdef OPPO_PE44
    wc.lpszClassName = L"OppoPe44";
#else
    wc.lpszClassName = L"OppoPe43";
#endif
    if (!RegisterClassW(&wc)) return 32;
#ifdef OPPO_PE44
    HWND wnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"WinPE 44",
#else
    HWND wnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"WinPE 43",
#endif
        WS_POPUP, (w - pw) / 2, min(h / 3, h - ph - unit / 2), pw, ph,
        NULL, NULL, wc.hInstance, NULL);
    if (!wnd) return 33;
    devices();
    secondsLeft = WaitSeconds;
    deadline = GetTickCount64() + 1000 * WaitSeconds;
    if (!SetTimer(wnd, 1, 1000, NULL)) return 34;
    ShowWindow(wnd, SW_SHOW);
    SetForegroundWindow(wnd);
    UpdateWindow(wnd);
    MSG msg;
    BOOL status;
    while ((status = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    KillTimer(wnd, 1);
    DestroyWindow(wnd);
#ifndef OPPO_PE44
    DeleteObject(normalFont);
    DeleteObject(largeFont);
#endif
    return status < 0 ? 35 : (UINT)msg.wParam;
}

void WINAPI ProbeEntry(void)
{
    snapshot();
    ExitProcess(run());
}
