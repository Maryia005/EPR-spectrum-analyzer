#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")

using Vec = std::vector<double>;

enum {
    ID_OPEN = 1, ID_AUTO, ID_RESET, ID_UNIT, ID_FREQ, ID_SMOOTH, ID_BMIN, ID_BMAX,
    ID_REFI, ID_REFS, ID_BASE, ID_MID, ID_OUT, ID_FILE
};

static const int LEFTW = 270;               // width of the left control panel
static const double H_OVER_MUB = 71.44773;  // g = 71.44773 * nu[GHz] / B[mT]

static Vec gB, gY, rB, ys, dt;              // raw field/signal, processed field (mT), signal, smoothed copy
static int sel[2] = {0, 0};                 // indices of the two draggable markers
static double vx0 = 0, vx1 = 1, vy0 = 0, vy1 = 1;   // current view
static double hx0 = 0, hx1 = 1, hy0 = 0, hy1 = 1;   // home view
static double gB0 = 0;                      // resonance field, mT
static bool loaded = false, ready = false;
static HWND hMain, hUnit, hOut, hFile, hBase, hMid;
static int dragIdx = -1;
static bool panning = false;
static POINT panStart;
static double pan0[4];

// ---------- numeric helpers ----------
static double medianOf(Vec v) {
    if (v.empty()) return 0;
    size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + m, v.end());
    return v[m];
}

static int oddw(int n, int limit) {
    n |= 1;
    if (n > limit) n = limit;
    if (n % 2 == 0) n--;
    return std::max(n, 3);
}

static Vec movavg(const Vec& y, int w) {
    int n = (int)y.size(), h = w / 2;
    Vec c(n + 1, 0.0), out(n);
    for (int i = 0; i < n; i++) c[i + 1] = c[i] + y[i];
    for (int i = 0; i < n; i++) {
        int lo = std::max(0, i - h), hi = std::min(n - 1, i + h);
        out[i] = (c[hi + 1] - c[lo]) / (hi - lo + 1);
    }
    return out;
}

// Replaces single-point outliers with the local median (median/MAD criterion)
static Vec despike(Vec y, int w = 7, double nsig = 6.0) {
    int n = (int)y.size(), h = w / 2;
    Vec med(n), d(n);
    for (int i = 0; i < n; i++) {
        Vec win;
        for (int k = i - h; k <= i + h; k++) win.push_back(y[std::min(std::max(k, 0), n - 1)]);
        med[i] = medianOf(win);
        d[i] = y[i] - med[i];
    }
    double md = medianOf(d);
    Vec a(n);
    for (int i = 0; i < n; i++) a[i] = std::fabs(d[i] - md);
    double mad = 1.4826 * medianOf(a);
    double th = nsig * std::max(mad, 1e-12);
    for (int i = h; i < n - h; i++)
        if (std::fabs(d[i]) > th) y[i] = med[i];
    return y;
}

// Linear baseline fitted to the first and last 10% of the points
static void removeBaseline(const Vec& B, Vec& y) {
    int n = (int)B.size(), m = std::max(3, n / 10);
    double sx = 0, sy = 0, sxx = 0, sxy = 0, cnt = 0;
    auto add = [&](int i) {
        sx += B[i]; sy += y[i]; sxx += B[i] * B[i]; sxy += B[i] * y[i]; cnt += 1;
    };
    for (int i = 0; i < m; i++) add(i);
    for (int i = n - m; i < n; i++) add(i);
    double den = cnt * sxx - sx * sx;
    if (std::fabs(den) < 1e-30) return;
    double a = (cnt * sxy - sx * sy) / den, b = (sy - a * sx) / cnt;
    for (int i = 0; i < n; i++) y[i] -= a * B[i] + b;
}

// Zero crossing of the smoothed signal between the two markers (closest to their midpoint)
static double zeroCross(int i1, int i2) {
    int a = std::min(i1, i2), b = std::max(i1, i2);
    double mid = 0.5 * (rB[a] + rB[b]), best = mid, bd = 1e300;
    bool found = false;
    for (int k = a; k < b; k++) {
        if ((dt[k] < 0) != (dt[k + 1] < 0) && dt[k + 1] != dt[k]) {
            double x = rB[k] - dt[k] * (rB[k + 1] - rB[k]) / (dt[k + 1] - dt[k]);
            if (std::fabs(x - mid) < bd) { bd = std::fabs(x - mid); best = x; found = true; }
        }
    }
    return found ? best : mid;
}

// ---------- input / parameters ----------
static bool getD(int id, double& v) {
    wchar_t buf[64];
    GetWindowTextW(GetDlgItem(hMain, id), buf, 64);
    for (wchar_t* p = buf; *p; ++p) if (*p == L',') *p = L'.';
    wchar_t* e;
    v = wcstod(buf, &e);
    return e != buf;
}

// Reads the first two numeric columns (field, signal); non-numeric lines are skipped
static bool loadDat(const wchar_t* path) {
    std::ifstream f(path);
    if (!f) return false;
    std::vector<std::pair<double, double>> rows;
    std::string line;
    while (std::getline(f, line)) {
        for (char& c : line) { if (c == ',') c = '.'; if (c == ';' || c == '\t' || c == '\r') c = ' '; }
        std::istringstream ss(line);
        std::string tok;
        std::vector<double> nums;
        bool ok = true;
        while (ss >> tok) {
            char* e;
            double v = strtod(tok.c_str(), &e);
            if (*e != 0) { ok = false; break; }
            nums.push_back(v);
        }
        if (ok && nums.size() >= 2) rows.push_back({nums[0], nums[1]});
    }
    if (rows.empty()) return false;
    std::sort(rows.begin(), rows.end());
    gB.clear(); gY.clear();
    for (auto& r : rows) { gB.push_back(r.first); gY.push_back(r.second); }
    return true;
}

static void updateResults() {
    if (!loaded) return;
    int i1 = sel[0], i2 = sel[1];
    double Hpp = std::fabs(rB[i2] - rB[i1]);
    double Ipp = std::fabs(ys[i2] - ys[i1]);
    bool mid = SendMessageW(hMid, BM_GETCHECK, 0, 0) == BST_CHECKED;
    double B0 = mid ? 0.5 * (rB[i1] + rB[i2]) : zeroCross(i1, i2);
    gB0 = B0;

    // double integral of the derivative signal (relative units)
    int n = (int)rB.size();
    Vec cum(n, 0.0);
    for (int i = 1; i < n; i++) cum[i] = cum[i - 1] + 0.5 * (ys[i] + ys[i - 1]) * (rB[i] - rB[i - 1]);
    double cmin = *std::min_element(cum.begin(), cum.end()), area = 0;
    for (int i = 1; i < n; i++)
        area += 0.5 * ((cum[i] - cmin) + (cum[i - 1] - cmin)) * (rB[i] - rB[i - 1]);

    wchar_t b[256];
    std::wstring s;
    swprintf_s(b, L"H0 = %.2f G\r\n", B0 * 10); s += b;
    swprintf_s(b, L"dHpp = %.2f G\r\n", Hpp * 10); s += b;
    swprintf_s(b, L"Ipp = %.5g a.u.\r\n", Ipp); s += b;
    swprintf_s(b, L"Double integral = %.5g\r\n", area); s += b;
    double nu, ri, rs;
    if (getD(ID_FREQ, nu) && nu > 0 && B0 > 0) {
        swprintf_s(b, L"g = %.5f\r\n", H_OVER_MUB * nu / B0); s += b;
    }
    if (getD(ID_REFI, ri) && getD(ID_REFS, rs) && ri != 0) {
        swprintf_s(b, L"Spins ~ %.4g\r\n", rs * area / ri); s += b;
    }
    SetWindowTextW(hOut, s.c_str());
    RECT rc; GetClientRect(hMain, &rc);
    rc.left = LEFTW;
    InvalidateRect(hMain, &rc, FALSE);
}

static void resetView() {
    vx0 = hx0; vx1 = hx1; vy0 = hy0; vy1 = hy1;
    RECT rc; GetClientRect(hMain, &rc); rc.left = LEFTW;
    InvalidateRect(hMain, &rc, FALSE);
}

// Full processing pipeline: units, range, despike, baseline, smoothing, line detection
static void analyze() {
    if (gB.empty()) return;
    int ui = (int)SendMessageW(hUnit, CB_GETCURSEL, 0, 0);
    double k = ui == 0 ? 0.1 : (ui == 1 ? 1.0 : 1000.0);   // to mT
    double lo, hi, sm = 0;
    bool useRng = getD(ID_BMIN, lo) && getD(ID_BMAX, hi);
    getD(ID_SMOOTH, sm);

    Vec B, y;
    for (size_t i = 0; i < gB.size(); i++) {
        double b = gB[i] * k;
        if (useRng && (b < lo * 0.1 || b > hi * 0.1)) continue;
        B.push_back(b); y.push_back(gY[i]);
    }
    if (B.size() < 20) {
        MessageBoxW(hMain, L"Too few points in the selected range", L"Error", MB_ICONERROR);
        return;
    }
    y = despike(y);
    if (SendMessageW(hBase, BM_GETCHECK, 0, 0) == BST_CHECKED) removeBaseline(B, y);
    if (sm >= 5) y = movavg(y, oddw((int)sm, (int)y.size()));

    int n = (int)y.size();
    int w = oddw(std::max(n / 15, 9), n);
    Vec d = movavg(movavg(y, w), w);   // heavily smoothed copy used only to locate the line

    // line centre = steepest slope (edges ignored)
    int lo_i = n / 10, hi_i = n - n / 10, i0 = lo_i;
    double gmax = -1, g0 = 0;
    for (int i = std::max(lo_i, 1); i < std::min(hi_i, n - 1); i++) {
        double g = (d[i + 1] - d[i - 1]) / (B[i + 1] - B[i - 1]);
        if (std::fabs(g) > gmax) { gmax = std::fabs(g); i0 = i; g0 = g; }
    }
    int i1, i2;
    if (g0 > 0) {
        i1 = (int)(std::min_element(d.begin(), d.begin() + i0 + 1) - d.begin());
        i2 = (int)(std::max_element(d.begin() + i0, d.end()) - d.begin());
    } else {
        i1 = (int)(std::max_element(d.begin(), d.begin() + i0 + 1) - d.begin());
        i2 = (int)(std::min_element(d.begin() + i0, d.end()) - d.begin());
    }
    rB = B; ys = y; dt = d;
    sel[0] = i1; sel[1] = i2;
    loaded = true;

    hx0 = rB.front() * 10; hx1 = rB.back() * 10;
    double mn = *std::min_element(ys.begin(), ys.end()), mx = *std::max_element(ys.begin(), ys.end());
    double pad = 0.05 * (mx - mn);
    if (pad == 0) pad = 1;
    hy0 = mn - pad; hy1 = mx + pad;
    resetView();
    updateResults();
}

// ---------- drawing ----------
static RECT innerRect() {
    RECT rc; GetClientRect(hMain, &rc);
    RECT r = {LEFTW + 70, 12, rc.right - 15, rc.bottom - 40};
    return r;
}
static double PX(double x, const RECT& r) { return r.left + (x - vx0) / (vx1 - vx0) * (r.right - r.left); }
static double PY(double y, const RECT& r) { return r.bottom - (y - vy0) / (vy1 - vy0) * (r.bottom - r.top); }

static double niceStep(double range) {
    double raw = range / 6.0, mag = std::pow(10.0, std::floor(std::log10(raw)));
    double f = raw / mag;
    double nf = f < 1.5 ? 1 : (f < 3.5 ? 2 : (f < 7.5 ? 5 : 10));
    return nf * mag;
}

static void drawPlot(HDC dc, int W, int H) {
    RECT full = {0, 0, W, H};
    FillRect(dc, &full, (HBRUSH)GetStockObject(WHITE_BRUSH));
    RECT r = {70, 12, W - 15, H - 40};   // plot area in local coordinates

    auto lpx = [&](double x) { return r.left + (x - vx0) / (vx1 - vx0) * (r.right - r.left); };
    auto lpy = [&](double y) { return r.bottom - (y - vy0) / (vy1 - vy0) * (r.bottom - r.top); };

    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));

    HPEN grid = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
    HPEN axis = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    SelectObject(dc, grid);
    double sx = niceStep(vx1 - vx0), sy = niceStep(vy1 - vy0);
    for (double x = std::ceil(vx0 / sx) * sx; x <= vx1; x += sx) {
        int px = (int)lpx(x);
        MoveToEx(dc, px, r.top, nullptr); LineTo(dc, px, r.bottom);
        wchar_t t[32]; swprintf_s(t, L"%g", x);
        SetTextAlign(dc, TA_CENTER | TA_TOP);
        TextOutW(dc, px, r.bottom + 4, t, (int)wcslen(t));
    }
    for (double y = std::ceil(vy0 / sy) * sy; y <= vy1; y += sy) {
        int py = (int)lpy(y);
        MoveToEx(dc, r.left, py, nullptr); LineTo(dc, r.right, py);
        wchar_t t[32]; swprintf_s(t, L"%g", y);
        SetTextAlign(dc, TA_RIGHT | TA_TOP);
        TextOutW(dc, r.left - 4, py - 7, t, (int)wcslen(t));
    }
    const wchar_t* xl = L"H, G";
    const wchar_t* yl = L"dI/dH, a.u.";
    SetTextAlign(dc, TA_CENTER | TA_TOP);
    TextOutW(dc, (r.left + r.right) / 2, r.bottom + 22, xl, (int)wcslen(xl));
    SetTextAlign(dc, TA_LEFT | TA_TOP);
    TextOutW(dc, 4, 2, yl, (int)wcslen(yl));

    if (loaded) {
        int save = SaveDC(dc);
        IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);

        HPEN zero = CreatePen(PS_SOLID, 1, RGB(150, 150, 150));
        SelectObject(dc, zero);
        MoveToEx(dc, r.left, (int)lpy(0), nullptr); LineTo(dc, r.right, (int)lpy(0));

        auto drawCurve = [&](const Vec& v, COLORREF col, int wd) {
            HPEN p = CreatePen(PS_SOLID, wd, col);
            HGDIOBJ old = SelectObject(dc, p);
            std::vector<POINT> pts(v.size());
            for (size_t i = 0; i < v.size(); i++) {
                pts[i].x = (LONG)lpx(rB[i] * 10);
                pts[i].y = (LONG)std::max(-30000.0, std::min(30000.0, lpy(v[i])));
            }
            Polyline(dc, pts.data(), (int)pts.size());
            SelectObject(dc, old); DeleteObject(p);
        };
        drawCurve(ys, RGB(60, 110, 180), 1);    // spectrum
        drawCurve(dt, RGB(255, 150, 20), 2);    // smoothed copy

        HPEN gp = CreatePen(PS_DASH, 1, RGB(0, 128, 0));   // H0 line
        SelectObject(dc, gp);
        int gx = (int)lpx(gB0 * 10);
        MoveToEx(dc, gx, r.top, nullptr); LineTo(dc, gx, r.bottom);
        DeleteObject(gp);

        HBRUSH rb = CreateSolidBrush(RGB(220, 40, 30));    // markers
        SelectObject(dc, rb);
        SelectObject(dc, GetStockObject(NULL_PEN));
        for (int k = 0; k < 2; k++) {
            int cx = (int)lpx(rB[sel[k]] * 10), cy = (int)lpy(ys[sel[k]]);
            Ellipse(dc, cx - 6, cy - 6, cx + 6, cy + 6);
        }
        DeleteObject(rb); DeleteObject(zero);
        RestoreDC(dc, save);
    }
    SelectObject(dc, axis);
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, r.left, r.top, r.right, r.bottom);
    DeleteObject(grid); DeleteObject(axis);
}

// ---------- window ----------
static void openFile() {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {sizeof(ofn)};
    ofn.hwndOwner = hMain;
    ofn.lpstrFilter = L"DAT (*.dat)\0*.dat\0All files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;
    if (!loadDat(path)) {
        MessageBoxW(hMain, L"No numeric columns found in the file", L"Error", MB_ICONERROR);
        return;
    }
    const wchar_t* name = wcsrchr(path, L'\\');
    SetWindowTextW(hFile, name ? name + 1 : path);
    analyze();
}

static void mk(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h,
               int id, HWND parent, HINSTANCE hi, HWND* out = nullptr) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                             (HMENU)(INT_PTR)id, hi, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    if (out) *out = c;
}

static void zoom(int mx, int my, bool up, bool onlyY, bool onlyX) {
    RECT r = innerRect();
    double f = up ? 0.8 : 1.25;
    double xd = vx0 + (mx - r.left) / (double)(r.right - r.left) * (vx1 - vx0);
    double yd = vy0 + (r.bottom - my) / (double)(r.bottom - r.top) * (vy1 - vy0);
    if (!onlyY) { double a = xd - (xd - vx0) * f, b = xd + (vx1 - xd) * f; vx0 = a; vx1 = b; }
    if (!onlyX) { double a = yd - (yd - vy0) * f, b = yd + (vy1 - yd) * f; vy0 = a; vy1 = b; }
    RECT rc; GetClientRect(hMain, &rc); rc.left = LEFTW;
    InvalidateRect(hMain, &rc, FALSE);
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        hMain = h;
        HINSTANCE hi = ((LPCREATESTRUCT)l)->hInstance;
        mk(L"BUTTON", L"Open .dat", BS_PUSHBUTTON, 8, 8, 250, 26, ID_OPEN, h, hi);
        mk(L"STATIC", L"No file selected", 0, 8, 38, 250, 18, ID_FILE, h, hi, &hFile);
        mk(L"STATIC", L"Field units in file:", 0, 8, 60, 250, 16, 0, h, hi);
        mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 8, 78, 80, 120, ID_UNIT, h, hi, &hUnit);
        SendMessageW(hUnit, CB_ADDSTRING, 0, (LPARAM)L"G");
        SendMessageW(hUnit, CB_ADDSTRING, 0, (LPARAM)L"mT");
        SendMessageW(hUnit, CB_ADDSTRING, 0, (LPARAM)L"T");
        SendMessageW(hUnit, CB_SETCURSEL, 0, 0);
        struct F { const wchar_t* t; int id; const wchar_t* def; };
        F fs[] = {
            {L"Frequency, GHz (for g)", ID_FREQ, L"9.4"},
            {L"Smoothing (window, 0 = off)", ID_SMOOTH, L"0"},
            {L"Range from, G (empty = all)", ID_BMIN, L""},
            {L"Range to, G", ID_BMAX, L""},
            {L"Reference double integral (opt.)", ID_REFI, L""},
            {L"Reference spin count (opt.)", ID_REFS, L""}};
        int y = 108;
        for (auto& f : fs) {
            mk(L"STATIC", f.t, 0, 8, y, 250, 16, 0, h, hi);
            mk(L"EDIT", f.def, WS_BORDER | ES_AUTOHSCROLL, 8, y + 17, 130, 22, f.id, h, hi);
            y += 44;
        }
        mk(L"BUTTON", L"Remove linear baseline", BS_AUTOCHECKBOX, 8, y, 250, 20, ID_BASE, h, hi, &hBase);
        SendMessageW(hBase, BM_SETCHECK, BST_CHECKED, 0);
        mk(L"BUTTON", L"H0 = midpoint between markers", BS_AUTOCHECKBOX, 8, y + 22, 250, 20, ID_MID, h, hi, &hMid);
        mk(L"BUTTON", L"Auto-detect (reset markers)", BS_PUSHBUTTON, 8, y + 48, 250, 26, ID_AUTO, h, hi);
        mk(L"BUTTON", L"Reset zoom", BS_PUSHBUTTON, 8, y + 78, 250, 26, ID_RESET, h, hi);
        mk(L"STATIC",
           L"Left button: drag markers\nWheel: zoom X and Y\nShift+wheel: Y only\n"
           L"Ctrl+wheel: X only\nRight button: pan\nDouble click: reset zoom",
           0, 8, y + 110, 250, 96, 0, h, hi);
        mk(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY | WS_VSCROLL, 8, y + 210, 250, 130,
           ID_OUT, h, hi, &hOut);
        ready = true;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == ID_OPEN) openFile();
        else if (id == ID_AUTO) analyze();
        else if (id == ID_RESET) resetView();
        else if (id == ID_MID) updateResults();
        else if (ready && code == EN_CHANGE && (id == ID_FREQ || id == ID_REFI || id == ID_REFS))
            updateResults();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cl; GetClientRect(h, &cl);
        RECT lp = {0, 0, LEFTW, cl.bottom};
        FillRect(dc, &lp, GetSysColorBrush(COLOR_BTNFACE));
        int W = cl.right - LEFTW, H = cl.bottom;
        if (W > 0 && H > 0) {
            HDC mem = CreateCompatibleDC(dc);            // double buffering
            HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
            HGDIOBJ old = SelectObject(mem, bmp);
            drawPlot(mem, W, H);
            BitBlt(dc, LEFTW, 0, W, H, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp); DeleteDC(mem);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE: {
        RECT rc; GetClientRect(h, &rc); rc.left = LEFTW;
        InvalidateRect(h, &rc, FALSE);
        return 0;
    }
    case WM_LBUTTONDBLCLK: resetView(); return 0;
    case WM_LBUTTONDOWN: {
        if (!loaded) return 0;
        int mx = (short)LOWORD(l), my = (short)HIWORD(l);
        RECT r = innerRect();
        double best = 15;
        dragIdx = -1;
        for (int k = 0; k < 2; k++) {
            double dx = PX(rB[sel[k]] * 10, r) - mx, dy = PY(ys[sel[k]], r) - my;
            double d = std::hypot(dx, dy);
            if (d < best) { best = d; dragIdx = k; }
        }
        if (dragIdx >= 0) SetCapture(h);
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (loaded) {
            panning = true;
            panStart.x = (short)LOWORD(l); panStart.y = (short)HIWORD(l);
            pan0[0] = vx0; pan0[1] = vx1; pan0[2] = vy0; pan0[3] = vy1;
            SetCapture(h);
        }
        return 0;
    case WM_MOUSEMOVE: {
        int mx = (short)LOWORD(l), my = (short)HIWORD(l);
        RECT r = innerRect();
        if (panning) {
            double dx = (mx - panStart.x) / (double)(r.right - r.left) * (pan0[1] - pan0[0]);
            double dy = (my - panStart.y) / (double)(r.bottom - r.top) * (pan0[3] - pan0[2]);
            vx0 = pan0[0] - dx; vx1 = pan0[1] - dx;
            vy0 = pan0[2] + dy; vy1 = pan0[3] + dy;
            RECT rc; GetClientRect(h, &rc); rc.left = LEFTW;
            InvalidateRect(h, &rc, FALSE);
        } else if (dragIdx >= 0 && loaded) {
            double xd = vx0 + (mx - r.left) / (double)(r.right - r.left) * (vx1 - vx0);
            double target = xd / 10.0;
            auto it = std::lower_bound(rB.begin(), rB.end(), target);
            int idx = (int)(it - rB.begin());
            if (idx >= (int)rB.size()) idx = (int)rB.size() - 1;
            if (idx > 0 && std::fabs(rB[idx - 1] - target) < std::fabs(rB[idx] - target)) idx--;
            sel[dragIdx] = idx;
            updateResults();
        }
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        dragIdx = -1; panning = false;
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        if (!loaded) return 0;
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        ScreenToClient(h, &p);
        RECT r = innerRect();
        if (!PtInRect(&r, p)) return 0;
        WORD keys = GET_KEYSTATE_WPARAM(w);
        zoom(p.x, p.y, GET_WHEEL_DELTA_WPARAM(w) > 0, (keys & MK_SHIFT) != 0, (keys & MK_CONTROL) != 0);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(_In_ HINSTANCE hi, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int show) {
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"EPRTool";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, L"EPRTool", L"EPR Spectrum Analyzer", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, 1200, 820, nullptr, nullptr, hi, nullptr);
    ShowWindow(w, show);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
