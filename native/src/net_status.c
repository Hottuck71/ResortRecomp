/* The online window. The game's own window only opens once everyone is in, so this says what online play is doing
   while players connect, and once this PC is in a room it shows the room: a seat for each player with their number
   in the player's colour, their name, what they play with and their delay to the host, and empty seats still
   waiting. The host's Start button begins the game with whoever is there. It runs on its own thread, so the
   network code can wait without it freezing; Cancel ends the wait. */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include "net_status.h"

#define ID_BUTTON 1
#define ID_START 2
#define WM_NEW_TEXT (WM_APP + 1)
#define WM_FAILED (WM_APP + 2)
#define WM_NEW_ROOM (WM_APP + 3)
#define MAX_SEATS 4

static HANDLE thread, ready;
static HWND window, label, button, start_button;
static CRITICAL_SECTION lock;
static char text[2048];
static volatile LONG cancelled, start_pressed;
static int shown, off_screen; /* off_screen: the self-test, never in sight or focus */
static HFONT font, font_bold, font_big, font_small;
static HBRUSH back_brush; /* the window's pale blue-grey, behind the text too */

/* The room, as last given (under lock), and as drawn (window thread only). */
typedef struct {
    int on, host, start_ok;
    unsigned count, max, me;
    char title[96];
    NetRoomSeat seats[MAX_SEATS];
} Room;
static Room room_given, room_shown;

/* Layout of the client area, in pixels at 96 DPI (the window isn't DPI-scaled: Windows stretches it). */
#define CLIENT_W 560
#define CLIENT_H 420
#define SEAT_X 18
#define SEAT_Y 62
#define SEAT_H 52
#define SEAT_GAP 8
#define TEXT_Y (SEAT_Y + MAX_SEATS * (SEAT_H + SEAT_GAP) + 4)

static COLORREF player_colour(unsigned i) {
    static const COLORREF c[MAX_SEATS] = {RGB(0, 140, 230), RGB(226, 58, 58), RGB(46, 170, 80), RGB(236, 170, 0)};
    return c[i % MAX_SEATS];
}

static void fill_round(HDC dc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF edge) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, x, y, x + w, y + h, r, r);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void put_text(HDC dc, const char* s, int x, int y, int w, int h, HFONT f, COLORREF c, UINT how) {
    RECT r = {x, y, x + w, y + h};
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextA(dc, s, -1, &r, how | DT_NOPREFIX);
}

/* A seat: a white card, the player's number on a disc of their colour, the name and controller, and on the right
   the delay with three bars (green under 60 ms, yellow under 120, red above). */
static void draw_seat(HDC dc, unsigned i, const Room* r) {
    int y = SEAT_Y + (int)i * (SEAT_H + SEAT_GAP), filled = i < r->count, mine = filled && i == r->me;
    fill_round(dc, SEAT_X, y, CLIENT_W - 2 * SEAT_X, SEAT_H, 14, filled ? RGB(255, 255, 255) : RGB(243, 245, 248),
               mine ? player_colour(i) : RGB(214, 219, 226));
    COLORREF disc = filled ? player_colour(i) : RGB(200, 204, 210);
    HBRUSH b = CreateSolidBrush(disc);
    HPEN p = CreatePen(PS_SOLID, 1, disc);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Ellipse(dc, SEAT_X + 10, y + 8, SEAT_X + 46, y + 44);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
    char n[8];
    snprintf(n, sizeof n, "P%u", i + 1);
    put_text(dc, n, SEAT_X + 10, y + 8, 36, 36, font_bold, RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (!filled) {
        put_text(dc, i < r->max ? "Waiting for a player..." : "No seat (the room is smaller)", SEAT_X + 60, y, 300, SEAT_H,
                 font, RGB(140, 146, 156), DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const NetRoomSeat* s = &r->seats[i];
    char name[64];
    snprintf(name, sizeof name, "%s%s", s->name[0] ? s->name : "Player", mine ? "  (you)" : "");
    put_text(dc, name, SEAT_X + 60, y + 7, 300, 22, font_bold, RGB(30, 38, 52), DT_SINGLELINE | DT_END_ELLIPSIS);
    char sub[64];
    snprintf(sub, sizeof sub, "%s%s", i == 0 ? "Host - " : "", s->remote ? "Wii Remote" : "Keyboard or gamepad");
    put_text(dc, sub, SEAT_X + 60, y + 28, 300, 18, font_small, RGB(110, 116, 128), DT_SINGLELINE);
    char ping[32];
    COLORREF level = RGB(46, 170, 80);
    int bars = 3;
    if (s->ping_ms == -1) snprintf(ping, sizeof ping, "host");
    else if (s->ping_ms < 0) snprintf(ping, sizeof ping, "measuring");
    else {
        snprintf(ping, sizeof ping, "%d ms", s->ping_ms);
        if (s->ping_ms >= 120) level = RGB(226, 58, 58), bars = 1;
        else if (s->ping_ms >= 60) level = RGB(236, 170, 0), bars = 2;
    }
    int right = CLIENT_W - SEAT_X - 14;
    put_text(dc, ping, right - 150, y, 104, SEAT_H, font, RGB(60, 66, 78), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    for (int k = 0; k < 3; k++) {
        int h = 8 + k * 7, x = right - 34 + k * 12;
        COLORREF c = s->ping_ms == -1 || s->ping_ms < 0 ? RGB(200, 204, 210) : k < bars ? level : RGB(214, 219, 226);
        fill_round(dc, x, y + 38 - h, 8, h, 3, c, c);
    }
}

static void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(w, &ps);
    RECT all;
    GetClientRect(w, &all);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bits = CreateCompatibleBitmap(screen, all.right, all.bottom);
    HGDIOBJ old = SelectObject(dc, bits);
    FillRect(dc, &all, back_brush);
    SetBkMode(dc, TRANSPARENT);
    const Room* r = &room_shown;
    if (r->on) {
        /* the band along the top: the room's name, and how full it is */
        HBRUSH band = CreateSolidBrush(RGB(0, 120, 210));
        RECT top = {0, 0, all.right, 48};
        FillRect(dc, &top, band);
        DeleteObject(band);
        put_text(dc, r->title, 18, 0, 380, 48, font_big, RGB(255, 255, 255), DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        char full[48];
        snprintf(full, sizeof full, "%u of %u players", r->count, r->max);
        put_text(dc, full, all.right - 200, 0, 182, 48, font, RGB(220, 236, 255), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        for (unsigned i = 0; i < MAX_SEATS; i++) draw_seat(dc, i, r);
    }
    BitBlt(screen, 0, 0, all.right, all.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bits);
    DeleteDC(dc);
    EndPaint(w, &ps);
}

/* Puts the text and buttons where the room layout or the plain one has them. */
static void arrange(HWND w) {
    RECT inside;
    GetClientRect(w, &inside);
    int room = room_shown.on;
    SetWindowPos(label, NULL, 18, room ? TEXT_Y : 16, inside.right - 36, room ? inside.bottom - TEXT_Y - 54 : inside.bottom - 72,
                 SWP_NOZORDER);
    SetWindowPos(button, NULL, inside.right - 118, inside.bottom - 44, 100, 30, SWP_NOZORDER);
    SetWindowPos(start_button, NULL, inside.right - 268, inside.bottom - 44, 140, 30, SWP_NOZORDER);
    ShowWindow(start_button, room && room_shown.host ? SW_SHOW : SW_HIDE);
    EnableWindow(start_button, room_shown.start_ok);
}

static LRESULT CALLBACK window_proc(HWND w, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_COMMAND:
        if (LOWORD(wp) == ID_BUTTON) DestroyWindow(w);
        if (LOWORD(wp) == ID_START && room_shown.start_ok) {
            InterlockedExchange(&start_pressed, 1);
            EnableWindow(start_button, FALSE);
            SetWindowTextA(start_button, "Starting...");
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        InterlockedExchange(&cancelled, 1);
        PostQuitMessage(0);
        return 0;
    case WM_PAINT:
        paint(w);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NEW_TEXT: {
        char copy[sizeof text];
        EnterCriticalSection(&lock);
        memcpy(copy, text, sizeof copy);
        LeaveCriticalSection(&lock);
        SetWindowTextA(label, copy);
        InvalidateRect(label, NULL, TRUE);
        return 0;
    }
    case WM_NEW_ROOM: {
        int was = room_shown.on;
        EnterCriticalSection(&lock);
        room_shown = room_given;
        LeaveCriticalSection(&lock);
        if (!was) {
            char title[128];
            snprintf(title, sizeof title, "Wii Sports Resort online - %s", room_shown.title);
            SetWindowTextA(w, title);
        }
        arrange(w);
        InvalidateRect(w, NULL, FALSE);
        return 0;
    }
    case WM_FAILED:
        SetWindowTextA(button, "Close");
        SetWindowTextA(w, "Wii Sports Resort online: couldn't start");
        ShowWindow(start_button, SW_HIDE);
        FlashWindow(w, TRUE);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, RGB(40, 48, 62));
        SetBkColor((HDC)wp, RGB(234, 238, 244));
        return (LRESULT)back_brush;
    }
    return DefWindowProcA(w, message, wp, lp);
}

static HFONT make_font(const LOGFONTA* base, int height, int weight) {
    LOGFONTA f = *base;
    f.lfHeight = height;
    f.lfWeight = weight;
    f.lfQuality = CLEARTYPE_QUALITY;
    return CreateFontIndirectA(&f);
}

static DWORD WINAPI run(LPVOID unused) {
    (void)unused;
    HINSTANCE instance = GetModuleHandleA(NULL);
    WNDCLASSA kind = {0};
    kind.lpfnWndProc = window_proc;
    kind.hInstance = instance;
    kind.hCursor = LoadCursor(NULL, IDC_ARROW);
    kind.hbrBackground = NULL;
    kind.lpszClassName = "WsrOnlineStatus";
    RegisterClassA(&kind);
    back_brush = CreateSolidBrush(RGB(234, 238, 244));
    RECT want = {0, 0, CLIENT_W, CLIENT_H};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    int width = want.right - want.left, height = want.bottom - want.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    if (off_screen) x = y = -6000;
    window = CreateWindowExA(off_screen ? WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW : 0, kind.lpszClassName, "Wii Sports Resort online", style,
                             x, y, width, height, NULL, NULL, instance, NULL);
    label = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, window, NULL, instance, NULL);
    start_button = CreateWindowExA(0, "BUTTON", "Start now", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10, window,
                                   (HMENU)ID_START, instance, NULL);
    button = CreateWindowExA(0, "BUTTON", "Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 10, 10, window,
                             (HMENU)ID_BUTTON, instance, NULL);
    NONCLIENTMETRICSA metrics = {sizeof metrics};
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0);
    font = make_font(&metrics.lfMessageFont, -15, FW_NORMAL);
    font_bold = make_font(&metrics.lfMessageFont, -16, FW_BOLD);
    font_big = make_font(&metrics.lfMessageFont, -22, FW_BOLD);
    font_small = make_font(&metrics.lfMessageFont, -13, FW_NORMAL);
    SendMessageA(label, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(button, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(start_button, WM_SETFONT, (WPARAM)font_bold, TRUE);
    arrange(window);
    SendMessageA(window, WM_NEW_TEXT, 0, 0);
    SendMessageA(window, WM_NEW_ROOM, 0, 0);
    ShowWindow(window, off_screen ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    SetEvent(ready);
    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        if (IsDialogMessageA(window, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    DeleteObject(font);
    DeleteObject(font_bold);
    DeleteObject(font_big);
    DeleteObject(font_small);
    window = NULL;
    return 0;
}

void net_status_open(int show) {
    InitializeCriticalSection(&lock);
    shown = show;
    if (!show) return;
    ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
    if (thread) WaitForSingleObject(ready, 5000);
}

void net_status(const char* format, ...) {
    if (!shown) return;
    va_list args;
    va_start(args, format);
    EnterCriticalSection(&lock);
    vsnprintf(text, sizeof text, format, args);
    LeaveCriticalSection(&lock);
    va_end(args);
    if (window) PostMessageA(window, WM_NEW_TEXT, 0, 0);
}

void net_status_room(const char* title, const NetRoomSeat* seats, unsigned count, unsigned max, unsigned me, int host,
                     int start_ok) {
    if (!shown) return;
    Room r;
    memset(&r, 0, sizeof r);
    r.on = 1;
    r.host = host;
    r.start_ok = start_ok;
    r.count = count > MAX_SEATS ? MAX_SEATS : count;
    r.max = max > MAX_SEATS ? MAX_SEATS : max;
    r.me = me;
    snprintf(r.title, sizeof r.title, "%s", title);
    for (unsigned i = 0; i < r.count; i++) r.seats[i] = seats[i];
    EnterCriticalSection(&lock);
    int same = !memcmp(&r, &room_given, sizeof r);
    room_given = r;
    LeaveCriticalSection(&lock);
    if (!same && window) PostMessageA(window, WM_NEW_ROOM, 0, 0);
}

int net_status_cancelled(void) { return cancelled != 0; }
int net_status_start_pressed(void) { return start_pressed != 0; }
int net_status_shown(void) { return shown && window; }

void net_status_fail(const char* message) {
    if (!shown || !thread) return;
    if (!cancelled) {
        net_status("%s", message);
        if (window) PostMessageA(window, WM_FAILED, 0, 0);
    }
    WaitForSingleObject(thread, INFINITE); /* until the player closes it */
}

/* Draws the window into a BMP with PrintWindow, which copies only this window's own pixels. */
static int save_window(const char* path) {
    RECT r;
    GetWindowRect(window, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    int ok = PrintWindow(window, dc, PW_RENDERFULLCONTENT) != 0;
    FILE* f = ok ? fopen(path, "wb") : NULL;
    if (f) {
        BITMAPFILEHEADER head = {0};
        head.bfType = 0x4D42;
        head.bfOffBits = sizeof head + sizeof info.bmiHeader;
        head.bfSize = head.bfOffBits + (DWORD)(w * h * 4);
        fwrite(&head, sizeof head, 1, f);
        fwrite(&info.bmiHeader, sizeof info.bmiHeader, 1, f);
        fwrite(bits, 4, (size_t)w * (size_t)h, f);
        fclose(f);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return f != NULL;
}

int net_status_self_test(const char* folder) {
    char path[600];
    off_screen = 1;
    net_status_open(1);
    if (!window) return 1;
    net_status("Connecting to the relay relay.example.net:51020 for room ABC123...");
    Sleep(300);
    snprintf(path, sizeof path, "%s/status-connecting.bmp", folder);
    int ok = save_window(path);
    NetRoomSeat seats[3] = {{"crazyman12", -1, 1}, {"Sam", 24, 1}, {"Alex", 87, 0}};
    net_status_room("Room ABC123", seats, 3, 4, 0, 1, 1);
    net_status("Give the others the room code ABC123 (relay relay.example.net:51020). Press Start now to play with "
               "the players here, or wait for more.");
    Sleep(400);
    snprintf(path, sizeof path, "%s/status-waiting.bmp", folder);
    ok = save_window(path) && ok;
    EnterCriticalSection(&lock);
    snprintf(text, sizeof text, "The host's game didn't answer.");
    LeaveCriticalSection(&lock);
    PostMessageA(window, WM_NEW_TEXT, 0, 0);
    PostMessageA(window, WM_FAILED, 0, 0);
    Sleep(400);
    snprintf(path, sizeof path, "%s/status-failed.bmp", folder);
    ok = save_window(path) && ok;
    net_status_close();
    return ok ? 0 : 1;
}

void net_status_close(void) {
    if (!shown || !thread) return;
    if (window) PostMessageA(window, WM_CLOSE, 0, 0);
    WaitForSingleObject(thread, 5000);
    cancelled = 0; /* closing it ourselves isn't a cancel */
}
