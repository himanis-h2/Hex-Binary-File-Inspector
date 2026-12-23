// main.cpp - Hex & Binary File Inspector (Win32 Unicode GUI).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <cerrno>
#include "buffer.h"
#include "view.h"

// ---- Command / control IDs ------------------------------------------------
enum {
    IDM_FILE_OPEN = 101,
    IDM_FILE_CLOSE,
    IDM_FILE_EXIT,
    IDM_VIEW_INSPECTOR,
    IDM_OPT_HEXJUMP,
    IDM_OPT_ASCIISEARCH,
    IDM_HELP_CONTROLS,
    IDM_HELP_ABOUT,
    IDC_PROMPT_EDIT = 1001,
    IDC_PROMPT_LABEL = 1003,
    IDD_PROMPT = 101
};

static const wchar_t* APP_TITLE = L"Hex & Binary File Inspector";
static const COLORREF kBg      = RGB(32, 32, 32);
static const COLORREF kFg      = RGB(224, 224, 224);
static const COLORREF kHi      = RGB(0, 120, 215);
static const COLORREF kHiText  = RGB(255, 255, 255);
static const int kBytesPerLine = 16;

struct App; // fwd

struct CanvasData {
    App* app;
    int mode;          // 0 = hex pane, 1 = ascii pane
    uint64_t top_line; // first visible 16-byte row
};

struct App {
    FileWindow file;
    uint64_t cursor = 0;
    bool inspector_visible = false;
    HWND main = nullptr, hex = nullptr, ascii = nullptr, inspector = nullptr, status = nullptr;
    HFONT font = nullptr;
    int line_h = 16;
    int char_w = 8;
};

static App g_app;

// Forward declarations (defined below).
static void MoveCursor(App& app, uint64_t new_cursor);
static void HandleAppKey(App& app, WPARAM vk);

// ---- Small helpers ---------------------------------------------------------
static std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s(n - 1, '\0'); // -1 drops the NUL terminator
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::wstring FmtU64(uint64_t v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%llu", (unsigned long long)v);
    return std::wstring(buf);
}

static std::wstring FmtHex(uint64_t v, bool wide_offsets) {
    wchar_t buf[40];
    if (wide_offsets) swprintf(buf, 40, L"0x%016llX", (unsigned long long)v);
    else              swprintf(buf, 40, L"0x%08llX",  (unsigned long long)v);
    return std::wstring(buf);
}

// Parses "0x1A2B", "1a2b" (hex when prefixed) or decimal text into an offset.
static bool ParseOffsetText(const std::wstring& text, uint64_t& out) {
    size_t i = 0;
    while (i < text.size() && iswspace(text[i])) ++i;
    while (i + 1 < text.size() && text[i] == L'0' && (text[i+1] == L'x' || text[i+1] == L'X')) { i += 2; break; }
    if (i >= text.size()) return false;
    errno = 0;
    wchar_t* end = nullptr;
    unsigned long long v = _wcstoui64(text.c_str() + i, &end, 16);
    if (end == text.c_str() + i || errno == ERANGE) return false;
    while (*end == L' ' || iswspace(*end)) ++end;
    if (*end != L'\0') return false;
    out = (uint64_t)v;
    return true;
}

// ---- Canvas helpers ---------------------------------------------------------
static uint64_t TotalLines(const App& app) {
    uint64_t size = app.file.file_size();
    return size ? (size + kBytesPerLine - 1) / kBytesPerLine : 0;
}

static uint64_t MaxTopLine(const App& app, uint64_t visible_lines) {
    uint64_t total = TotalLines(app);
    if (total <= visible_lines) return 0;
    return total - visible_lines;
}

static uint64_t VisibleLines(const App& app, HWND hwnd) {
    RECT rc; GetClientRect(hwnd, &rc);
    uint64_t v = (uint64_t)((rc.bottom - rc.top) / app.line_h);
    return v ? v : 1;
}

static void SyncScroll(App& app, uint64_t top) {
    // Keep both panes scrolled to the same 16-byte row.
    CanvasData* cdh = app.hex     ? (CanvasData*)GetWindowLongPtrW(app.hex, GWLP_USERDATA) : nullptr;
    CanvasData* cdA = app.ascii   ? (CanvasData*)GetWindowLongPtrW(app.ascii, GWLP_USERDATA) : nullptr;
    if (cdh) cdh->top_line = top;
    if (cdA) cdA->top_line = top;
    if (app.hex)   InvalidateRect(app.hex, nullptr, FALSE);
    if (app.ascii) InvalidateRect(app.ascii, nullptr, FALSE);
}

static void PaintCanvas(App& app, CanvasData* cd, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    if (W <= 0 || H <= 0) { EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HBITMAP oldbmp = (HBITMAP)SelectObject(mem, bmp);
    HFONT oldfont = (HFONT)SelectObject(mem, app.font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, kFg);

    HBRUSH bg = CreateSolidBrush(kBg);
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    uint64_t size = app.file.file_size();
    int line_h = app.line_h;
    bool wide_offsets = size > 0xFFFFFFFFull;

    if (size == 0) {
        RECT tr = { 8, 8, W - 8, 8 + line_h * 2 };
        DrawTextW(mem, L"(empty file)", -1, &tr, DT_NOPREFIX | DT_SINGLELINE | DT_LEFT | DT_TOP);
    } else {
        uint64_t total = TotalLines(app);
        uint64_t visible = VisibleLines(app, hwnd);
        uint64_t max_top = MaxTopLine(app, visible);
        if (cd->top_line > max_top) cd->top_line = max_top;

        SCROLLINFO si = {};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = (int)(total > 0 ? (total - 1 < 0x7FFFFFFF ? total - 1 : 0x7FFFFFFF) : 0);
        si.nPage = (UINT)(visible < 0x7FFFFFFF ? visible : 0x7FFFFFFF);
        si.nPos = (int)(cd->top_line < 0x7FFFFFFF ? cd->top_line : 0x7FFFFFFF);
        SetScrollInfo(hwnd, SB_VERT, &si, TRUE);

        for (uint64_t row = cd->top_line; row < total && (row - cd->top_line) < visible; ++row) {
            uint64_t row_off = row * (uint64_t)kBytesPerLine;
            uint8_t line[kBytesPerLine];
            int n = (int)app.file.read_bytes(row_off, line, sizeof(line));
            int y = (int)((row - cd->top_line) * (uint64_t)line_h);

            std::wstring text;
            text.reserve(96);
            if (cd->mode == 0) {
                text += FmtHex(row_off, wide_offsets);
                text += L"  ";
                for (int j = 0; j < kBytesPerLine; ++j) {
                    if (j < n) {
                        wchar_t b[4];
                        swprintf(b, 4, L"%02X ", line[j]);
                        text += b;
                    } else {
                        text += L"   ";
                    }
                }
                text += L" ";
                for (int j = 0; j < kBytesPerLine; ++j) {
                    unsigned char c = (j < n) ? line[j] : 0;
                    text += (c >= 0x20 && c < 0x7F) ? (wchar_t)c : L'.';
                }
            } else {
                for (int j = 0; j < kBytesPerLine; ++j) {
                    if (j < n) {
                        unsigned char c = line[j];
                        text += (c >= 0x20 && c < 0x7F) ? (wchar_t)c : L'.';
                    } else {
                        text += L' ';
                    }
                }
            }

            RECT tr = { 0, y, W, y + line_h };
            DrawTextW(mem, text.c_str(), -1, &tr, DT_NOPREFIX | DT_SINGLELINE | DT_LEFT | DT_TOP);

            // Highlight the cursor cell.
            if (app.cursor >= row_off && app.cursor < row_off + (uint64_t)kBytesPerLine
                && (int)(app.cursor - row_off) < n) {
                int idx = (int)(app.cursor - row_off);
                int x0, cw;
                if (cd->mode == 0) {
                    int prefix_chars = (wide_offsets ? 16 : 8) + 2 /* "0x" */ + 2 /* spaces */;
                    x0 = (prefix_chars + idx * 3) * app.char_w;
                    cw = 2 * app.char_w;
                } else {
                    x0 = idx * app.char_w;
                    cw = app.char_w;
                }
                RECT cell = { x0, y, x0 + cw, y + line_h };
                HBRUSH hb = CreateSolidBrush(kHi);
                FillRect(mem, &cell, hb);
                DeleteObject(hb);
                SetTextColor(mem, kHiText);
                if (cd->mode == 0) {
                    wchar_t pair[3];
                    swprintf(pair, 3, L"%02X", line[idx]);
                    DrawTextW(mem, pair, 2, &cell, DT_NOPREFIX | DT_SINGLELINE | DT_LEFT | DT_TOP);
                } else {
                    wchar_t one[2] = { (wchar_t)line[idx], 0 };
                    DrawTextW(mem, one, 1, &cell, DT_NOPREFIX | DT_SINGLELINE | DT_LEFT | DT_TOP);
                }
                SetTextColor(mem, kFg);
            }
        }
    }

    // Present the double-buffered back buffer to the window.
    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);

    SelectObject(mem, oldfont);
    SelectObject(mem, oldbmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

// ---- Canvas window procedure -------------------------------------------------
static LRESULT CALLBACK CanvasWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    CanvasData* cd = (CanvasData*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!cd) return DefWindowProcW(hwnd, msg, wParam, lParam);
    App& app = *cd->app;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1; // PaintCanvas fills the background
    case WM_PAINT:
        PaintCanvas(app, cd, hwnd);
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_VSCROLL: {
        uint64_t visible = VisibleLines(app, hwnd);
        uint64_t max_top = MaxTopLine(app, visible);
        uint64_t top = cd->top_line;
        int code = LOWORD(wParam);
        switch (code) {
        case SB_LINEUP:   if (top > 0) top--; break;
        case SB_LINEDOWN: if (top < max_top) top++; break;
        case SB_PAGEUP:   top = (top >= visible) ? top - visible : 0; break;
        case SB_PAGEDOWN: top = (top + visible < max_top) ? top + visible : max_top; break;
        case SB_TOP:       top = 0; break;
        case SB_BOTTOM:    top = max_top; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: top = (uint64_t)(int)HIWORD(wParam); break;
        default: break;
        }
        if (top > max_top) top = max_top;
        if (top != cd->top_line) SyncScroll(app, top);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        uint64_t visible = VisibleLines(app, hwnd);
        uint64_t max_top = MaxTopLine(app, visible);
        int lines = (delta < 0) ? 3 : -3;
        int64_t top = (int64_t)cd->top_line + lines;
        if (top < 0) top = 0;
        if ((uint64_t)top > max_top) top = (int64_t)max_top;
        if ((uint64_t)top != cd->top_line) SyncScroll(app, (uint64_t)top);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        uint64_t total = TotalLines(app);
        if (!total) return 0;
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        int row = (int)(cd->top_line + (uint64_t)(y / app.line_h));
        if (row >= (int)total) row = (int)total - 1;
        int col = x / app.char_w;
        int idx;
        if (cd->mode == 0) {
            bool wide_offsets = app.file.file_size() > 0xFFFFFFFFull;
            int prefix_chars = (wide_offsets ? 16 : 8) + 2 + 2;
            idx = (col >= prefix_chars) ? (col - prefix_chars) / 3 : 0;
            if (idx > 15) idx = 15;
            if (idx < 0) idx = 0;
        } else {
            idx = col;
            if (idx > 15) idx = 15;
            if (idx < 0) idx = 0;
        }
        uint64_t off = (uint64_t)row * (uint64_t)kBytesPerLine + (uint64_t)idx;
        MoveCursor(app, off);
        return 0;
    }
    case WM_KEYDOWN: {
        switch (wParam) {
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        case VK_PRIOR: case VK_NEXT: case VK_HOME: case VK_END:
        case VK_TAB:
            HandleAppKey(app, wParam);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

// ---- Modal prompt dialog (Ctrl+H jump / Ctrl+F ASCII search) ---------------------
struct PromptData {
    std::wstring title;
    std::wstring prompt;
    std::wstring initial;
    std::wstring result;
    bool ok = false;
};

static INT_PTR CALLBACK PromptDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG: {
        PromptData* d = (PromptData*)lParam;
        SetWindowLongPtrW(hDlg, GWLP_USERDATA, (LONG_PTR)d);
        SetWindowTextW(hDlg, d->title.c_str());
        SetWindowTextW(GetDlgItem(hDlg, IDC_PROMPT_LABEL), d->prompt.c_str());
        SetWindowTextW(GetDlgItem(hDlg, IDC_PROMPT_EDIT), d->initial.c_str());
        // Center on owner.
        HWND owner = GetParent(hDlg);
        if (owner) {
            RECT ro, wr;
            GetWindowRect(owner, &ro);
            GetWindowRect(hDlg, &wr);
            int x = ro.left + ((ro.right - ro.left) - (wr.right - wr.left)) / 2;
            int y = ro.top + ((ro.bottom - ro.top) - (wr.bottom - wr.top)) / 2;
            SetWindowPos(hDlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        SetFocus(GetDlgItem(hDlg, IDC_PROMPT_EDIT));
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        PromptData* d = (PromptData*)GetWindowLongPtrW(hDlg, GWLP_USERDATA);
        if (id == IDOK) {
            wchar_t buf[1024];
            GetWindowTextW(GetDlgItem(hDlg, IDC_PROMPT_EDIT), buf, 1024);
            d->result = buf;
            d->ok = true;
            EndDialog(hDlg, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }
    case WM_CLOSE:
        EndDialog(hDlg, IDCANCEL);
        return 0;
    }
    return FALSE;
}

static bool PromptWide(HWND owner, const wchar_t* title, const wchar_t* prompt,
                       const wchar_t* initial, std::wstring& result) {
    PromptData d;
    d.title = title ? title : L"";
    d.prompt = prompt ? prompt : L"";
    d.initial = initial ? initial : L"";
    int r = (int)DialogBoxParamW((HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE),
                                  MAKEINTRESOURCEW(IDD_PROMPT), owner,
                                  PromptDlgProc, (LPARAM)&d);
    if (r == IDOK && d.ok) {
        result = d.result;
        return true;
    }
    return false;
}

// ---- App state actions ---------------------------------------------------------
static void UpdateTitle(App& app) {
    std::wstring t = APP_TITLE;
    if (!app.file.is_synthetic() && !app.file.path().empty()) t += L" - " + app.file.path();
    else t += L" - synthetic test buffer";
    SetWindowTextW(app.main, t.c_str());
}

static void EnsureCursorVisible(App& app) {
    if (!app.hex) return;
    uint64_t total = TotalLines(app);
    if (!total) return;
    uint64_t line = app.cursor / (uint64_t)kBytesPerLine;
    uint64_t visible = VisibleLines(app, app.hex);
    uint64_t max_top = MaxTopLine(app, visible);
    CanvasData* cd = (CanvasData*)GetWindowLongPtrW(app.hex, GWLP_USERDATA);
    if (!cd) return;
    uint64_t top = cd->top_line;
    if (line < top) top = line;
    if (line >= top + visible) top = line - visible + 1;
    if (top > max_top) top = max_top;
    SyncScroll(app, top);
}

static void UpdateStatus(App& app) {
    if (!app.status) return;
    bool wide_offsets = app.file.file_size() > 0xFFFFFFFFull;

    std::wstring p0;
    if (app.file.is_synthetic()) p0 = L"synthetic test buffer (" + FmtU64(app.file.file_size()) + L" bytes)";
    else p0 = app.file.path() + L" (" + FmtU64(app.file.file_size()) + L" bytes)";
    SendMessageW(app.status, SB_SETTEXTW, 0, (LPARAM)p0.c_str());

    std::wstring p1 = L"cursor: " + FmtHex(app.cursor, wide_offsets) + L" (" + FmtU64(app.cursor) + L")";
    SendMessageW(app.status, SB_SETTEXTW, 1, (LPARAM)p1.c_str());

    std::wstring p2 = L"window: [" + FmtHex(app.file.window_base(), wide_offsets)
                     + L" .. " + FmtHex(app.file.window_end(), wide_offsets)
                     + L")  lines: " + FmtU64(TotalLines(app));
    SendMessageW(app.status, SB_SETTEXTW, 2, (LPARAM)p2.c_str());
}

static void UpdateInspector(App& app) {
    if (!app.inspector) return;
    bool wide_offsets = app.file.file_size() > 0xFFFFFFFFull;
    uint64_t size = app.file.file_size();

    std::wstring t;
    t += L"File     : ";
    t += app.file.is_synthetic() ? L"(synthetic test buffer)" : app.file.path();
    t += L"\r\n";
    t += L"Size     : " + FmtU64(size) + L" bytes (" + FmtHex(size, wide_offsets) + L")\r\n";
    t += L"Cursor   : " + FmtHex(app.cursor, wide_offsets) + L" (" + FmtU64(app.cursor) + L")\r\n";
    t += L"Window   : [" + FmtHex(app.file.window_base(), wide_offsets) + L" .. " + FmtHex(app.file.window_end(), wide_offsets) + L")\r\n";
    t += L"------------------------------------------------------------\r\n";

    if (size == 0) {
        t += L"(empty file)";
        SetWindowTextW(app.inspector, t.c_str());
        return;
    }

    uint8_t dump[16];
    size_t dn = app.file.read_bytes(app.cursor, dump, sizeof(dump));
    t += L"Bytes at cursor (little-endian order):\r\n  ";
    for (size_t i = 0; i < dn; ++i) {
        wchar_t b[4];
        swprintf(b, 4, L"%02X ", dump[i]);
        t += b;
    }
    if (dn < sizeof(dump)) t += L"(" + FmtU64((uint64_t)dn) + L" of 16 available)";
    t += L"\r\n------------------------------------------------------------\r\n";
    t += L"Little-endian decode at cursor:\r\n";

    uint8_t tmp[8] = {0};
    size_t n = app.file.read_bytes(app.cursor, tmp, sizeof(tmp));
    auto flag = [&](size_t w) -> std::wstring {
        if (n >= w) return std::wstring();
        return L"  <EOF: only " + FmtU64((uint64_t)n) + L" byte(s) available>";
    };

    if (n >= 1) {
        t += L"  U8   : " + FmtU64((uint64_t)view::decode_u8(tmp))
           + L"  (" + FmtHex((uint64_t)view::decode_u8(tmp), false) + L")\r\n";
    } else t += flag(1) + L"\r\n";
    if (n >= 2) {
        uint16_t v = view::decode_u16(tmp);
        t += L"  U16  : " + FmtU64(v) + L"  (" + FmtHex(v, false) + L")\r\n";
        t += L"  I16  : " + std::to_wstring((int)view::decode_i16(tmp)) + L"\r\n";
    } else t += flag(2) + L"\r\n";
    if (n >= 4) {
        uint32_t v = view::decode_u32(tmp);
        t += L"  U32  : " + FmtU64(v) + L"  (" + FmtHex(v, false) + L")\r\n";
        t += L"  I32  : " + std::to_wstring((int)view::decode_i32(tmp)) + L"\r\n";
        float f = view::decode_f32(tmp);
        wchar_t fb[64]; swprintf(fb, 64, L"%.9g", (double)f);
        t += L"  F32  : " + std::wstring(fb) + L"\r\n";
    } else t += flag(4) + L"\r\n";
    if (n >= 8) {
        uint64_t v = view::decode_u64(tmp);
        t += L"  U64  : " + FmtU64(v) + L"  (" + FmtHex(v, false) + L")\r\n";
        t += L"  I64  : " + std::to_wstring((long long)view::decode_i64(tmp)) + L"\r\n";
        double d = view::decode_f64(tmp);
        wchar_t db[64]; swprintf(db, 64, L"%.17g", d);
        t += L"  F64  : " + std::wstring(db) + L"\r\n";
    } else t += flag(8) + L"\r\n";

    SetWindowTextW(app.inspector, t.c_str());
}

static void MoveCursor(App& app, uint64_t new_cursor) {
    uint64_t size = app.file.file_size();
    uint64_t max_off = size ? size - 1 : 0;
    if (new_cursor > max_off) new_cursor = max_off;
    app.cursor = new_cursor;
    app.file.ensure_window(app.cursor);
    EnsureCursorVisible(app);
    if (app.hex) InvalidateRect(app.hex, nullptr, FALSE);
    if (app.ascii) InvalidateRect(app.ascii, nullptr, FALSE);
    UpdateStatus(app);
    UpdateInspector(app);
}

static void TogglePaneFocus(App& app) {
    HWND focus = GetFocus();
    if (focus == app.hex) SetFocus(app.ascii);
    else SetFocus(app.hex);
}

static void HandleAppKey(App& app, WPARAM vk) {
    uint64_t size = app.file.file_size();
    uint64_t max_off = size ? size - 1 : 0;
    uint64_t nc = app.cursor;
    switch (vk) {
    case VK_LEFT:  nc = (nc > 0) ? nc - 1 : 0; break;
    case VK_RIGHT: nc = (nc < max_off) ? nc + 1 : max_off; break;
    case VK_UP:    nc = (nc >= 16) ? nc - 16 : 0; break;
    case VK_DOWN:  nc = nc + 16; if (nc > max_off) nc = max_off; break;
    case VK_PRIOR: {
        uint64_t visible = app.hex ? VisibleLines(app, app.hex) : 1;
        uint64_t page = visible * (uint64_t)kBytesPerLine;
        nc = (nc >= page) ? nc - page : 0;
        break;
    }
    case VK_NEXT: {
        uint64_t visible = app.hex ? VisibleLines(app, app.hex) : 1;
        uint64_t page = visible * (uint64_t)kBytesPerLine;
        nc = nc + page; if (nc > max_off) nc = max_off;
        break;
    }
    case VK_HOME: nc = 0; break;
    case VK_END:  nc = max_off; break;
    case VK_TAB:  TogglePaneFocus(app); return;
    default: return;
    }
    if (nc != app.cursor) MoveCursor(app, nc);
}

static void LayoutChildren(App& app) {
    RECT rc; GetClientRect(app.main, &rc);
    int W = rc.right, H = rc.bottom;
    int statusH = 0;
    if (app.status) {
        RECT sr; GetWindowRect(app.status, &sr);
        statusH = sr.bottom - sr.top;
        if (statusH < 0) statusH = 0;
    }
    int inspW = app.inspector_visible ? 360 : 0;
    int asciiH = 160;
    if (H < asciiH + statusH + 60) asciiH = 0;
    int bodyW = W - inspW; if (bodyW < 0) bodyW = 0;
    int bodyH = H - asciiH - statusH; if (bodyH < 0) bodyH = 0;

    if (app.hex) MoveWindow(app.hex, 0, 0, bodyW, bodyH, TRUE);
    if (app.ascii) MoveWindow(app.ascii, 0, bodyH, bodyW, asciiH, TRUE);
    if (app.inspector) {
        if (app.inspector_visible) {
            ShowWindow(app.inspector, SW_SHOW);
            MoveWindow(app.inspector, bodyW, 0, inspW, H, TRUE);
        } else {
            ShowWindow(app.inspector, SW_HIDE);
        }
    }
    if (app.status) {
        int parts[3];
        parts[0] = bodyW / 2;
        parts[1] = bodyW * 3 / 4;
        parts[2] = -1;
        SendMessageW(app.status, SB_SETPARTS, 3, (LPARAM)parts);
        MoveWindow(app.status, 0, H - statusH, W, statusH, TRUE);
    }
}

// ---- Menu / hotkey actions ------------------------------------------------------
static void DoOpenFile(App& app) {
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app.main;
    ofn.lpstrFilter = L"All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return; // cancelled or error

    if (app.file.open_file(ofn.lpstrFile)) {
        app.cursor = 0;
        UpdateTitle(app);
        LayoutChildren(app);
        if (app.hex) InvalidateRect(app.hex, nullptr, FALSE);
        if (app.ascii) InvalidateRect(app.ascii, nullptr, FALSE);
        UpdateStatus(app);
        UpdateInspector(app);
        SetFocus(app.hex);
    } else {
        MessageBoxW(app.main, app.file.error().c_str(), APP_TITLE, MB_ICONERROR | MB_OK);
    }
}

static void DoCloseFile(App& app) {
    app.file.close_to_synthetic();
    app.cursor = 0;
    UpdateTitle(app);
    if (app.hex) InvalidateRect(app.hex, nullptr, FALSE);
    if (app.ascii) InvalidateRect(app.ascii, nullptr, FALSE);
    UpdateStatus(app);
    UpdateInspector(app);
    SetFocus(app.hex);
}

static void DoJumpToOffset(App& app) {
    std::wstring initial = FmtHex(app.cursor, app.file.file_size() > 0xFFFFFFFFull);
    std::wstring result;
    if (!PromptWide(app.main, L"Jump to Hex Offset",
                    L"Enter target offset in hex (0x prefix optional):",
                    initial.c_str(), result)) {
        return;
    }
    uint64_t off = 0;
    if (!ParseOffsetText(result, off)) {
        MessageBoxW(app.main, L"Could not parse offset. Examples: 0x1A2B, 1A2B, 4096",
                    APP_TITLE, MB_ICONWARNING | MB_OK);
        return;
    }
    MoveCursor(app, off);
}

static void DoSearchAsciiForward(App& app) {
    std::wstring result;
    if (!PromptWide(app.main, L"ASCII Forward Search",
                    L"Enter ASCII text to search for (forward from cursor):",
                    L"", result)) {
        return;
    }
    if (result.empty()) return;
    std::string pat = ToUtf8(result);
    uint64_t found = 0;
    if (app.file.search_forward(app.cursor, pat, found)) {
        MoveCursor(app, found);
    } else {
        MessageBoxW(app.main, L"Pattern not found from cursor onward.",
                    APP_TITLE, MB_ICONINFORMATION | MB_OK);
    }
}

static void DoToggleInspector(App& app) {
    app.inspector_visible = !app.inspector_visible;
    HMENU hmen = GetMenu(app.main);
    if (hmen) {
        CheckMenuItem(hmen, IDM_VIEW_INSPECTOR,
                     MF_BYCOMMAND | (app.inspector_visible ? MF_CHECKED : MF_UNCHECKED));
    }
    LayoutChildren(app);
    UpdateInspector(app);
    if (app.inspector_visible) SetFocus(app.inspector);
    else SetFocus(app.hex);
}

static void ShowControlsHelp(HWND owner) {
    const wchar_t* text =
        L"Keyboard controls:\r\n"
        L"\r\n"
        L"  Left / Right Arrow   move cursor -1 / +1 byte\r\n"
        L"  Up / Down Arrow      move cursor -16 / +16 bytes (one hex row)\r\n"
        L"  PageUp / PageDown    page scroll (one screenful of rows)\r\n"
        L"  Home / End           jump to start / end of file\r\n"
        L"  Tab                  switch focus between Hex pane and ASCII pane\r\n"
        L"  Ctrl+O               open file\r\n"
        L"  Ctrl+H               jump to hex offset (0x prefix optional)\r\n"
        L"  Ctrl+F               search ASCII forward from cursor\r\n"
        L"  Ctrl+I               toggle the Data Inspector panel\r\n"
        L"\r\n"
        L"Mouse: click a byte to move the cursor; mouse wheel scrolls.";
    MessageBoxW(owner, text, L"Controls", MB_OK | MB_ICONINFORMATION);
}

static void ShowAbout(HWND owner) {
    const wchar_t* text =
        L"Hex & Binary File Inspector version: 20261223.02\r\n"
        L"MIT License\r\n"
        L"\r\n"
        L"Copyright (c) 2026 Himanis Haldar\r\n"
        L"\r\n"
        L"Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the \"Software\"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:\r\n"
        L"\r\n"
        L"The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.\r\n"
        L"\r\n"
        L"THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.";
    MessageBoxW(owner, text, L"About", MB_OK | MB_ICONINFORMATION);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App& app = g_app;
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_FILE_OPEN:        DoOpenFile(app); return 0;
        case IDM_FILE_CLOSE:       DoCloseFile(app); return 0;
        case IDM_FILE_EXIT:        DestroyWindow(hwnd); return 0;
        case IDM_VIEW_INSPECTOR:   DoToggleInspector(app); return 0;
        case IDM_OPT_HEXJUMP:      DoJumpToOffset(app); return 0;
        case IDM_OPT_ASCIISEARCH:  DoSearchAsciiForward(app); return 0;
        case IDM_HELP_CONTROLS:    ShowControlsHelp(hwnd); return 0;
        case IDM_HELP_ABOUT:       ShowAbout(hwnd); return 0;
        }
        return 0;
    case WM_KEYDOWN:
        HandleAppKey(app, wParam);
        return 0;
    case WM_SIZE:
        LayoutChildren(app);
        return 0;
    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(kBg);
        FillRect((HDC)wParam, &rc, bg);
        DeleteObject(bg);
        return 1;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

// ---- Menu ----------------------------------------------------------------------
static HMENU BuildMenu() {
    HMENU men = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_FILE_OPEN, L"&Open...\tCtrl+O");
    AppendMenuW(file, MF_STRING, IDM_FILE_CLOSE, L"&Close");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(men, MF_POPUP, (UINT_PTR)file, L"&File");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, IDM_VIEW_INSPECTOR, L"&Data Inspector Panel\tCtrl+I");
    AppendMenuW(men, MF_POPUP, (UINT_PTR)view, L"&View");

    HMENU opts = CreatePopupMenu();
    AppendMenuW(opts, MF_STRING, IDM_OPT_HEXJUMP, L"&Hex Search (jump to offset)\tCtrl+H");
    AppendMenuW(opts, MF_STRING, IDM_OPT_ASCIISEARCH, L"&ASCII Search\tCtrl+F");
    AppendMenuW(men, MF_POPUP, (UINT_PTR)opts, L"&Options");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, IDM_HELP_CONTROLS, L"&Controls");
    AppendMenuW(help, MF_STRING, IDM_HELP_ABOUT, L"&About");
    AppendMenuW(men, MF_POPUP, (UINT_PTR)help, L"&Help");
    return men;
}

// ---- Self test (headless verification of buffer + view logic) -----------------------
static int SelfTest() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok) failures++;
    };

    // 1) Synthetic buffer: LE decoding + partial reads + search.
    {
        FileWindow fw;
        check(fw.file_size() == FileWindow::kSyntheticBytes, "synthetic size == 1 MiB");
        uint8_t tmp[8];
        size_t n = fw.read_bytes(0x100, tmp, 8);
        check(n == 8 && view::decode_u64(tmp) == 0x0102030405060708ull, "decode u64 @0x100");
        n = fw.read_bytes(0x200, tmp, 4);
        check(n == 4 && view::decode_u32(tmp) == 0xDEADBEEFu, "decode u32 @0x200");
        n = fw.read_bytes(0x300, tmp, 4);
        check(n == 4 && view::decode_f32(tmp) == 3.1415927f, "decode f32 @0x300");
        n = fw.read_bytes(0x400, tmp, 8);
        check(n == 8 && view::decode_f64(tmp) == 2.718281828459045, "decode f64 @0x400");
        n = fw.read_bytes(fw.file_size() - 4, tmp, 16);
        check(n == 4, "partial read near EOF returns 4");
        n = fw.read_bytes(fw.file_size(), tmp, 4);
        check(n == 0, "read at EOF returns 0");
        uint64_t found = 0;
        check(fw.search_forward(0, "HELLO HEX BINARY WORLD", found) && found == 0x800, "synthetic search finds marker @0x800");
        check(!fw.search_forward(0x800 + 21, "HELLO HEX BINARY WORLD", found), "synthetic search reports not-found past marker");
        fw.ensure_window(500000);
        check(fw.window_base() == 0 && fw.window_valid() == fw.file_size(), "synthetic window covers whole file");
    }

    // 2) File mode: window sliding, chunk-boundary search, EOF partial reads.
    {
        wchar_t tmpdir[MAX_PATH];
        GetTempPathW(MAX_PATH, tmpdir);
        std::wstring path = std::wstring(tmpdir) + L"hexbin_selftest.bin";
        const uint64_t fsize = 10000000;

        {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                check(false, "create temp file");
            } else {
                std::vector<uint8_t> chunk(1 << 20);
                for (uint64_t pos = 0; pos < fsize; pos += chunk.size()) {
                    uint64_t n = (fsize - pos < chunk.size()) ? (fsize - pos) : chunk.size();
                    for (uint64_t i = 0; i < n; ++i) chunk[(size_t)i] = (uint8_t)(((pos + i) * 7 + 3) & 0xFF);
                    DWORD w = 0;
                    WriteFile(h, chunk.data(), (DWORD)n, &w, nullptr);
                }
                CloseHandle(h);
            }
        }

        // Markers: one spanning the 4 MiB scan-chunk boundary, one deep in the file.
        const uint64_t marker1 = 4194297; // spans the 4*1MiB chunk boundary
        const uint64_t marker2 = 9500000;
        {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                check(false, "reopen temp file for markers");
            } else {
                const char* pat = "FINDME_PATTERN";
                const DWORD plen = 14;
                LARGE_INTEGER li; li.QuadPart = (LONGLONG)marker1;
                SetFilePointerEx(h, li, nullptr, FILE_BEGIN);
                DWORD w = 0; WriteFile(h, pat, plen, &w, nullptr);
                li.QuadPart = (LONGLONG)marker2;
                SetFilePointerEx(h, li, nullptr, FILE_BEGIN);
                WriteFile(h, pat, plen, &w, nullptr);
                CloseHandle(h);
            }
        }

        FileWindow fw;
        check(fw.open_file(path, 1048576), "open temp file (1 MiB window)");
        check(fw.file_size() == fsize, "file size == 10,000,000");

        fw.ensure_window(2500000);
        check(fw.window_base() == 2097152, "window base slides to 2 MiB-aligned");
        check(fw.window_valid() == 1048576, "window valid == 1 MiB mid-file");

        uint8_t b[16];
        size_t n = fw.read_bytes(2097152 + 1048576 - 8, b, 16);
        check(n == 16, "read across window edge returns 16");
        bool vals_ok = true;
        for (size_t i = 0; i < 16; ++i) {
            uint64_t off = 2097152 + 1048576 - 8 + i;
            if (b[i] != (uint8_t)(((off * 7 + 3) & 0xFF))) vals_ok = false;
        }
        check(vals_ok, "byte values correct across window edge");

        uint64_t found = 0;
        check(fw.search_forward(0, "FINDME_PATTERN", found) && found == marker1, "chunk-boundary search finds marker1");
        check(fw.search_forward(marker1 + 1, "FINDME_PATTERN", found) && found == marker2, "forward search finds marker2");
        check(!fw.search_forward(marker2 + 1, "FINDME_PATTERN", found), "search past last marker fails");

        n = fw.read_bytes(fsize - 4, b, 16);
        check(n == 4, "file partial read near EOF returns 4");
        n = fw.read_bytes(fsize, b, 4);
        check(n == 0, "file read at EOF returns 0");
    }

    printf("\nSELFTEST: %s (%d failure%s)\n", failures ? "FAILED" : "ALL TESTS PASSED",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

// ---- Entry point ------------------------------------------------------------------
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    // Parse command line: --selftest or an optional file path to open.
    bool selftest = false;
    std::wstring open_path;
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            for (int i = 1; i < argc; ++i) {
                std::wstring a = argv[i];
                if (a == L"--selftest") selftest = true;
                else if (open_path.empty()) open_path = a;
            }
            LocalFree(argv);
        }
    }
    if (selftest) return SelfTest();

    // Monospace font + metrics.
    {
        HDC hdc = GetDC(nullptr);
        int logpix = GetDeviceCaps(hdc, LOGPIXELSY);
        ReleaseDC(nullptr, hdc);
        g_app.font = CreateFontW(-MulDiv(10, logpix, 72), 0, 0, 0, FW_NORMAL,
                                 FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN,
                                 L"Consolas");
        TEXTMETRICW tm = {};
        hdc = GetDC(nullptr);
        HFONT old = (HFONT)SelectObject(hdc, g_app.font);
        GetTextMetricsW(hdc, &tm);
        SelectObject(hdc, old);
        ReleaseDC(nullptr, hdc);
        g_app.line_h = tm.tmHeight + 2;
        g_app.char_w = (tm.tmAveCharWidth > 0) ? tm.tmAveCharWidth : 8;
    }

    // Register window classes.
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CanvasWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.hbrBackground = CreateSolidBrush(kBg);
    wc.lpszClassName = L"HexCanvas";
    RegisterClassExW(&wc);

    WNDCLASSEXW mc = {};
    mc.cbSize = sizeof(mc);
    mc.style = CS_HREDRAW | CS_VREDRAW;
    mc.lpfnWndProc = MainWndProc;
    mc.hInstance = hInst;
    mc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1)); // app.ico
    mc.hIconSm = mc.hIcon;
    mc.hbrBackground = CreateSolidBrush(kBg);
    mc.lpszClassName = L"HexbinMain";
    RegisterClassExW(&mc);

    // Main window.
    g_app.main = CreateWindowExW(0, L"HexbinMain", APP_TITLE, WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
                                 nullptr, BuildMenu(), hInst, nullptr);
    if (!g_app.main) return 1;

    // Status bar (3 parts: file | cursor | window range).
    g_app.status = CreateStatusWindowW(WS_CHILD | WS_VISIBLE, L"", g_app.main, 1);

    // Data inspector panel (read-only, monospace, initially hidden).
    g_app.inspector = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | ES_READONLY | ES_MULTILINE |
                                       ES_AUTOVSCROLL | ES_LEFT | WS_VSCROLL,
                                       0, 0, 10, 10, g_app.main, nullptr, hInst, nullptr);
    SendMessageW(g_app.inspector, WM_SETFONT, (WPARAM)g_app.font, TRUE);

    // Hex pane + ASCII pane (custom canvas windows).
    CanvasData* cdh = new CanvasData{ &g_app, 0, 0 };
    CanvasData* cda = new CanvasData{ &g_app, 1, 0 };
    g_app.hex = CreateWindowExW(0, L"HexCanvas", nullptr,
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
                                0, 0, 10, 10, g_app.main, nullptr, hInst, cdh);
    g_app.ascii = CreateWindowExW(0, L"HexCanvas", nullptr,
                                  WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP,
                                  0, 0, 10, 10, g_app.main, nullptr, hInst, cda);

    ShowWindow(g_app.main, SW_SHOW);
    UpdateWindow(g_app.main);
    LayoutChildren(g_app);
    UpdateTitle(g_app);
    UpdateStatus(g_app);
    UpdateInspector(g_app);
    SetFocus(g_app.hex);

    // Optional file from the command line.
    if (!open_path.empty()) {
        if (g_app.file.open_file(open_path)) {
            g_app.cursor = 0;
            UpdateTitle(g_app);
            if (g_app.hex) InvalidateRect(g_app.hex, nullptr, FALSE);
            if (g_app.ascii) InvalidateRect(g_app.ascii, nullptr, FALSE);
            UpdateStatus(g_app);
            UpdateInspector(g_app);
        } else {
            MessageBoxW(g_app.main, g_app.file.error().c_str(), APP_TITLE, MB_ICONERROR | MB_OK);
        }
    }

    // Accelerators for Ctrl+O / Ctrl+I / Ctrl+H / Ctrl+F.
    ACCEL accels[] = {
        { FCONTROL | FVIRTKEY, 'O', IDM_FILE_OPEN },
        { FCONTROL | FVIRTKEY, 'I', IDM_VIEW_INSPECTOR },
        { FCONTROL | FVIRTKEY, 'H', IDM_OPT_HEXJUMP },
        { FCONTROL | FVIRTKEY, 'F', IDM_OPT_ASCIISEARCH },
    };
    HACCEL hAccel = CreateAcceleratorTableW(accels, (int)(sizeof(accels) / sizeof(accels[0])));

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        // Translate accelerators against the main window handle (not msg.hwnd):
        // accelerator WM_COMMAND must always be routed to the main window that
        // owns the command handlers, no matter which child control (e.g. the
        // Data Inspector edit) currently has keyboard focus.
        if (TranslateAcceleratorW(g_app.main, hAccel, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DeleteObject(g_app.font);
    if (hAccel) DestroyAcceleratorTable(hAccel);
    return (int)msg.wParam;
}