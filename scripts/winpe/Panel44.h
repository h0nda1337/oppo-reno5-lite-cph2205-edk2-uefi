/* SPDX-License-Identifier: BSD-2-Clause
 * Private to the WinPE 44 build of Probe.c. The photo of 43 showed the
 * FillRect background without any DrawText labels. Use the same rectangle
 * path for both the panel and its lettering, without system font calls.
 */
enum { PanelWidth = 340, PanelHeight = 420, Bottom = 364, DeviceRow = 242 };

/* Original 5 x 7 lettering. Each byte is one scanline, leftmost bit 4. */
static const BYTE letters[][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,2,12},
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, // A B
    {15,16,16,16,16,16,15}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {15,16,16,23,17,17,15}, {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14}, {7,2,2,2,2,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}, // Y Z
    {0,0,0,0,0,0,0}, {0,0,0,0,0,6,6}, {0,6,6,0,6,6,0},
    {0,0,31,0,31,0,0}, {1,1,2,4,8,16,16}, {0,0,0,31,0,0,0},
    {14,17,1,2,4,0,4}
};

static const BYTE *glyph(WCHAR c)
{
    if (c >= '0' && c <= '9') return letters[c - '0'];
    if (c >= 'a' && c <= 'z') c = (WCHAR)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return letters[10 + c - 'A'];
    static const WCHAR signs[] = L" .:=/-";
    for (UINT i = 0; signs[i]; ++i)
        if (c == signs[i]) return letters[36 + i];
    return letters[ARRAYSIZE(letters) - 1];
}

static void box(HDC dc, int x, int y, int width, int height)
{
    RECT r = { unit * x, unit * y, unit * (x + width), unit * (y + height) };
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

static void printLine(HDC dc, int x, int y, int size, COLORREF color, const WCHAR *s)
{
    SetDCBrushColor(dc, color);
    for (; *s && x + 5 * size <= PanelWidth - 8; ++s, x += 6 * size) {
        const BYTE *g = glyph(*s);
        for (int row = 0; row < 7; ++row) {
            int col = 0;
            while (col < 5) {
                if (!(g[row] & (16U >> col))) { ++col; continue; }
                int begin = col++;
                while (col < 5 && (g[row] & (16U >> col))) ++col;
                box(dc, x + begin * size, y + row * size, (col - begin) * size, size);
            }
        }
    }
}

static void draw(HWND wnd)
{
    const COLORREF white = RGB(241, 246, 249), mint = RGB(108, 241, 192);
    const COLORREF soft = RGB(168, 199, 220), amber = RGB(255, 190, 108);
    const COLORREF rule = RGB(48, 74, 95);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(wnd, &ps);
    SetDCBrushColor(dc, RGB(15, 27, 41));
    FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(DC_BRUSH));
    if (ps.rcPaint.top < Bottom * unit) {
        SetDCBrushColor(dc, rule);
        box(dc, 16, 43, 308, 1);
        box(dc, 16, 177, 308, 1);
        box(dc, 16, 295, 308, 1);
        box(dc, 16, 358, 308, 1);
        SetDCBrushColor(dc, mint);
        box(dc, 16, 16, 4, 14);
        printLine(dc, 28, 16, 2, mint, L"WINPE ARM64");
        printLine(dc, 220, 16, 2, soft, L"OPPO / 44");
        printLine(dc, 16, 56, 2, soft, L"MEMORIA FISICA DE WINDOWS");
        printLine(dc, 14, 82, 5, haveMemory ? white : amber, total.chars);
        printLine(dc, 16, 129, 2, white, geometry.chars);
        printLine(dc, 16, 151, 2, soft, available.chars);
        printLine(dc, 16, 190, 2, white, pages.chars);
        printLine(dc, 16, 217, 2, white, init.chars);
        printLine(dc, 181, 217, 2, cellResult ? amber : mint, cells.chars);
        printLine(dc, 16, DeviceRow, 2, soft, input.chars);
        printLine(dc, 16, 267, 2, soft, drives.chars);
        LINE ver = {0};
        add(&ver, keyRequested ? L"V / VER " : L"AUTO VER ");
        UINT first = ver.used;
        for (const WCHAR *s = version.chars; *s; ++s) {
            if ((*s >= '0' && *s <= '9') || (*s == '.' && first < ver.used)) {
                WCHAR ch[] = { *s, 0 };
                add(&ver, ch);
            }
        }
        if (ver.used == first) add(&ver, L"?");
        printLine(dc, 16, 308, 2, keyRequested ? mint : white, ver.chars);
        printLine(dc, 16, 334, 2, mint, L"V  VER       F2  CONSOLA");
    }
    LINE timer = {0};
    add(&timer, L"REINICIO EN ");
    number(&timer, secondsLeft);
    add(&timer, L" S");
    printLine(dc, 16, 372, 2, white, timer.chars);
    SetDCBrushColor(dc, rule);
    box(dc, 16, 397, 308, 5);
    SetDCBrushColor(dc, mint);
    if (secondsLeft) box(dc, 16, 397, (int)(308 * secondsLeft / WaitSeconds), 5);
    EndPaint(wnd, &ps);
}

static void refresh(HWND wnd)
{
    if (secondsLeft % 5 == 0) {
        devices();
        RECT row = { 0, DeviceRow * unit, PanelWidth * unit, (DeviceRow + 14) * unit };
        InvalidateRect(wnd, &row, FALSE);
    }
    RECT bottom = { 0, Bottom * unit, PanelWidth * unit, PanelHeight * unit };
    InvalidateRect(wnd, &bottom, FALSE);
}
