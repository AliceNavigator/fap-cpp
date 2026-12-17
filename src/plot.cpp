#include "plot.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace fap {

#if defined(_WIN32)
namespace {

const wchar_t* kClassName = L"FapBarChartWindow";
BarChart g_chart;

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                        nullptr, 0);
    if (len <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

HFONT make_font(int height, bool bold, int escapement = 0) {
    LOGFONTW lf{};
    lf.lfHeight = height;
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfEscapement = escapement;
    lf.lfOrientation = escapement;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    std::wcscpy(lf.lfFaceName, L"Segoe UI");
    return CreateFontIndirectW(&lf);
}

double nice_step(double raw) {
    if (!(raw > 0)) return 1.0;
    static const double candidates[] = {1.0, 1.2, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0};
    const double exponent = std::floor(std::log10(raw));
    const double base = std::pow(10.0, exponent);
    const double normalized = raw / base;
    for (double candidate : candidates) {
        if (normalized <= candidate) return candidate * base;
    }
    return 10.0 * base;
}

std::string format_count(double value) {
    char text[48];
    if (value >= 1e9) {
        std::snprintf(text, sizeof(text), "%.1fG", value / 1e9);
    } else if (value >= 1e6) {
        std::snprintf(text, sizeof(text), "%.1fM", value / 1e6);
    } else if (value >= 1e4) {
        std::snprintf(text, sizeof(text), "%.1fk", value / 1e3);
    } else if (value >= 100) {
        std::snprintf(text, sizeof(text), "%.0f", value);
    } else {
        std::snprintf(text, sizeof(text), "%g", value);
    }
    return text;
}

void draw_chart(HDC dc, const RECT& rc, const BarChart& chart) {
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;

    HBRUSH background = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(dc, &rc, background);
    DeleteObject(background);
    SetBkMode(dc, TRANSPARENT);

    const bool rotate = chart.rotate_x_labels;
    const int margin_left = 78;
    const int margin_right = 26;
    const int margin_top = 62;
    const int margin_bottom = rotate ? 150 : 82;
    const int plot_left = margin_left;
    const int plot_top = margin_top;
    const int plot_right = std::max(plot_left + 40, width - margin_right);
    const int plot_bottom = std::max(plot_top + 40, height - margin_bottom);
    const int plot_width = plot_right - plot_left;
    const int plot_height = plot_bottom - plot_top;

    HFONT title_font = make_font(-19, true);
    HFONT axis_font = make_font(-13, false);
    HFONT label_font = make_font(-14, false);
    HFONT value_font = make_font(-12, false);
    HFONT rotated_font = nullptr;
    HFONT rotated_value_font = make_font(-10, false, 900);

    // Title.
    HGDIOBJ old_font = SelectObject(dc, title_font);
    SetTextColor(dc, RGB(30, 30, 30));
    RECT title_rect{0, 14, width, 44};
    DrawTextW(dc, widen(chart.title).c_str(), -1, &title_rect,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER);

    // Y axis label (top-left).
    SelectObject(dc, axis_font);
    SetTextColor(dc, RGB(90, 90, 90));
    RECT ylabel_rect{8, plot_top - 26, margin_left - 8, plot_top - 6};
    DrawTextW(dc, widen(chart.y_label).c_str(), -1, &ylabel_rect,
              DT_LEFT | DT_SINGLELINE | DT_BOTTOM);

    double max_value = 0.0;
    for (double v : chart.values) max_value = std::max(max_value, v);
    const int tick_count = 5;
    const double tick_step =
        std::max(1.0, nice_step(std::max(max_value * 1.05, 1.0) / tick_count));
    const double y_max = tick_step * tick_count;

    HPEN axis_pen = CreatePen(PS_SOLID, 1, RGB(70, 70, 70));
    HPEN grid_pen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
    HPEN old_pen = static_cast<HPEN>(SelectObject(dc, grid_pen));

    for (int t = 1; t <= tick_count; ++t) {
        const double fraction = static_cast<double>(t) / tick_count;
        const int y = plot_bottom - static_cast<int>(fraction * plot_height);
        MoveToEx(dc, plot_left, y, nullptr);
        LineTo(dc, plot_right, y);
    }
    SelectObject(dc, axis_pen);
    MoveToEx(dc, plot_left, plot_top, nullptr);
    LineTo(dc, plot_left, plot_bottom);
    LineTo(dc, plot_right, plot_bottom);
    MoveToEx(dc, plot_left, plot_top, nullptr);
    LineTo(dc, plot_right, plot_top);

    // Y tick labels.
    SelectObject(dc, axis_font);
    SetTextColor(dc, RGB(70, 70, 70));
    for (int t = 0; t <= tick_count; ++t) {
        const double fraction = static_cast<double>(t) / tick_count;
        const double value = y_max * fraction;
        const int y = plot_bottom - static_cast<int>(fraction * plot_height);
        RECT label_rect{plot_left - 62, y - 9, plot_left - 8, y + 9};
        DrawTextW(dc, widen(format_count(value)).c_str(), -1, &label_rect,
                  DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    }

    const size_t count = chart.values.size();
    if (count > 0) {
        const double slot = static_cast<double>(plot_width) / count;
        const int bar_width = std::min(90, std::max(1, static_cast<int>(slot * 0.72)));
        HBRUSH bar_brush = CreateSolidBrush(RGB(70, 130, 180));
        HBRUSH old_brush = static_cast<HBRUSH>(SelectObject(dc, bar_brush));

        int label_step = 1;
        if (!chart.label_every_bar && chart.labels.size() > 0) {
            const int spacing = rotate ? 30 : 34;
            const int max_labels = std::max(6, plot_width / spacing);
            label_step = std::max<int>(1, static_cast<int>(std::ceil(
                                              static_cast<double>(count) / max_labels)));
        }

        // Rotated labels are as wide as the font height.  Shrink the font when
        // the bars are narrow so that neighbouring labels never overlap.
        if (rotate) {
            int label_height = 12;
            if (slot < 15.0) {
                label_height = std::max(7, static_cast<int>(std::floor(slot * 0.85)));
            }
            rotated_font = make_font(-label_height, false, 2700);
        }

        // Small tick marks below the axis make the label/bar mapping explicit.
        SelectObject(dc, axis_pen);
        SetTextAlign(dc, TA_LEFT | TA_TOP);

        for (size_t i = 0; i < count; ++i) {
            const double value = chart.values[i];
            const int cx = plot_left + static_cast<int>((i + 0.5) * slot);
            int bar_height = static_cast<int>(value / y_max * plot_height);
            if (bar_height > 0) {
                const int x0 = cx - bar_width / 2;
                const int y0 = plot_bottom - bar_height;
                RECT bar{x0, y0, x0 + bar_width, plot_bottom - 1};
                FillRect(dc, &bar, bar_brush);
            }

            if (i % static_cast<size_t>(label_step) == 0 && i < chart.labels.size()) {
                MoveToEx(dc, cx, plot_bottom, nullptr);
                LineTo(dc, cx, plot_bottom + 6);
                const std::wstring label = widen(chart.labels[i]);
                if (rotate) {
                    SelectObject(dc, rotated_font);
                    SetTextAlign(dc, TA_LEFT | TA_BASELINE);
                    SetTextColor(dc, RGB(40, 40, 40));
                    TextOutW(dc, cx - 5, plot_bottom + 14, label.c_str(),
                             static_cast<int>(label.size()));
                } else {
                    SelectObject(dc, label_font);
                    SetTextAlign(dc, TA_CENTER | TA_TOP);
                    SetTextColor(dc, RGB(40, 40, 40));
                    TextOutW(dc, cx, plot_bottom + 8, label.c_str(),
                             static_cast<int>(label.size()));
                }
            }
        }

        // Per-bar annotations.
        for (size_t i = 0; i < count && i < chart.value_labels.size(); ++i) {
            if (chart.value_labels[i].empty()) continue;
            const std::wstring text = widen(chart.value_labels[i]);
            const int cx = plot_left + static_cast<int>((i + 0.5) * slot);
            int bar_height = static_cast<int>(chart.values[i] / y_max * plot_height);
            const int top = plot_bottom - bar_height;

            if (count <= 20 && slot >= 44) {
                SelectObject(dc, value_font);
                SetTextAlign(dc, TA_CENTER | TA_BOTTOM);
                SetTextColor(dc, RGB(30, 30, 30));
                TextOutW(dc, cx, top - 4, text.c_str(), static_cast<int>(text.size()));
            } else {
                SelectObject(dc, rotated_value_font);
                SetTextAlign(dc, TA_LEFT | TA_BASELINE);
                SetTextColor(dc, RGB(30, 30, 30));
                TextOutW(dc, cx + 5, top - 4, text.c_str(), static_cast<int>(text.size()));
            }
        }
        SelectObject(dc, old_brush);
        DeleteObject(bar_brush);
    }

    // X axis label.
    SelectObject(dc, axis_font);
    SetTextAlign(dc, TA_LEFT | TA_TOP);
    SetTextColor(dc, RGB(90, 90, 90));
    RECT xlabel_rect{plot_left, height - 26, plot_right, height - 6};
    DrawTextW(dc, widen(chart.x_label).c_str(), -1, &xlabel_rect,
              DT_CENTER | DT_SINGLELINE | DT_TOP);

    SelectObject(dc, old_pen);
    DeleteObject(axis_pen);
    DeleteObject(grid_pen);
    DeleteObject(title_font);
    DeleteObject(axis_font);
    DeleteObject(label_font);
    DeleteObject(value_font);
    if (rotated_font) DeleteObject(rotated_font);
    DeleteObject(rotated_value_font);
    SelectObject(dc, old_font);
}

int preferred_width(const BarChart& chart) {
    int width = 1100;
    const size_t count = std::max(chart.values.size(), chart.labels.size());
    if (chart.rotate_x_labels && count > 40) {
        // Keep roughly 22 px per bar so every rotated label has room.
        width = 104 + static_cast<int>(count) * 22;
        width = std::min(2200, std::max(1100, width));
    }
    return width;
}

bool save_bitmap(const BarChart& chart, const std::string& path, int width, int height) {
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) {
        ReleaseDC(nullptr, screen);
        DeleteDC(mem);
        return false;
    }
    HGDIOBJ old_bitmap = SelectObject(mem, bitmap);
    RECT rc{0, 0, width, height};
    draw_chart(mem, rc, chart);
    SelectObject(mem, old_bitmap);

    const size_t stride = static_cast<size_t>(width) * 3;
    // Both the DIB section and BMP rows are 4-byte aligned.
    const size_t padded_stride = (stride + 3) & ~static_cast<size_t>(3);
    const DWORD pixel_bytes = static_cast<DWORD>(padded_stride * height);
    BITMAPFILEHEADER file_header{};
    file_header.bfType = 0x4D42;  // "BM"
    file_header.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    file_header.bfSize = file_header.bfOffBits + pixel_bytes;
    BITMAPINFOHEADER info = bmi.bmiHeader;
    info.biHeight = height;  // bottom-up file
    info.biSizeImage = pixel_bytes;

    bool ok = false;
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (fp) {
        std::fwrite(&file_header, sizeof(file_header), 1, fp);
        std::fwrite(&info, sizeof(info), 1, fp);
        const unsigned char* src = static_cast<const unsigned char*>(bits);
        std::vector<unsigned char> row(padded_stride, 0);
        for (int y = height - 1; y >= 0; --y) {
            std::memcpy(row.data(), src + static_cast<size_t>(y) * padded_stride, stride);
            std::fwrite(row.data(), 1, padded_stride, fp);
        }
        std::fclose(fp);
        ok = true;
    }

    DeleteObject(bitmap);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            const int width = rc.right;
            const int height = rc.bottom;
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, std::max(width, 1),
                                                    std::max(height, 1));
            HGDIOBJ old = SelectObject(mem, bitmap);
            draw_chart(mem, rc, g_chart);
            BitBlt(dc, 0, 0, width, height, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bitmap);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

}  // namespace

bool show_bar_chart(const BarChart& chart) {
    g_chart = chart;
    if (g_chart.values.empty()) return false;

    if (const char* snapshot = std::getenv("FAP_PLOT_SNAPSHOT")) {
        return save_bitmap(chart, snapshot, preferred_width(chart), 650);
    }

    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    if (!GetClassInfoExW(instance, kClassName, &wc)) {
        RegisterClassExW(&wc);
    }

    int width = preferred_width(chart);
    int height = 650;
    const int screen_w = GetSystemMetrics(SM_CXSCREEN);
    const int screen_h = GetSystemMetrics(SM_CYSCREEN);
    if (screen_w > 0 && width > screen_w - 80) {
        width = std::max(900, screen_w - 80);
    }
    if (screen_h > 0 && height > screen_h - 120) {
        height = std::max(420, screen_h - 120);
    }
    const int x = std::max(0, (screen_w - width) / 2);
    const int y = std::max(0, (screen_h - height) / 2);
    const std::wstring title = widen(chart.title);
    HWND hwnd = CreateWindowExW(0, kClassName, title.c_str(),
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y, width, height,
                                nullptr, nullptr, instance, nullptr);
    if (!hwnd) return false;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}
#else
bool show_bar_chart(const BarChart&) { return false; }
#endif

}  // namespace fap
