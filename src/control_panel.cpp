#include "control_panel.h"
#include "stream_asio.h"
#include "config.h"
#include "wasapi_tap.h"
#include <commctrl.h>
#include <shellapi.h>
#include <sstream>
#include <iomanip>
#include <cmath>

extern HINSTANCE g_hInstance;

namespace {

enum ControlIds : int {
    IDC_ASIO_COMBO       = 101,
    IDC_BTN_HW_PANEL     = 102,
    IDC_CHK_TAP_ENABLE   = 103,
    IDC_WASAPI_COMBO     = 104,
    IDC_CHANNEL_COMBO    = 105,
    IDC_SLIDER_GAIN      = 106,
    IDC_LBL_GAIN_VAL     = 107,
    IDC_CHK_LIMITER      = 108,
    IDC_LBL_STATUS       = 109,
    IDC_BTN_APPLY        = 110,
    IDC_BTN_CLOSE        = 111,
    IDC_BTN_VBCABLE      = 112,
    IDC_BTN_REFRESH      = 113,
    IDC_LBL_AUTO_INFO    = 114
};

struct PanelState {
    StreamASIO* driver = nullptr;
    bool closed = false;
    std::vector<AsioDriverEntry> asioDrivers;
    std::vector<WasapiEndpointInfo> wasapiDevices;
    HFONT fontNormal = nullptr;
    HFONT fontBold = nullptr;
    HWND hwndAsio = nullptr;
    HWND hwndWasapi = nullptr;
    HWND hwndChPair = nullptr;
    HWND hwndTapChk = nullptr;
    HWND hwndLimChk = nullptr;
    HWND hwndGainSlider = nullptr;
    HWND hwndGainVal = nullptr;
    HWND hwndAutoInfo = nullptr;
    HWND hwndStatus = nullptr;
};

static void SetFontAll(HWND hwnd, HFONT font) {
    SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

static void UpdateGainLabel(PanelState* st) {
    int pos = static_cast<int>(SendMessageW(st->hwndGainSlider, TBM_GETPOS, 0, 0));
    float db = (pos - 240) / 10.0f;
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(1) << (db >= 0.0f ? L"+" : L"") << db << L" dB";
    SetWindowTextW(st->hwndGainVal, oss.str().c_str());
}

static void UpdateAutoInfoLabel(PanelState* st) {
    int wasapiIdx = static_cast<int>(SendMessageW(st->hwndWasapi, CB_GETCURSEL, 0, 0));
    if (wasapiIdx == 0) {
        auto autoRes = ResolveAutoSilentEndpoint();
        if (autoRes.foundSafe) {
            std::wstring msg = L"Auto Zero-Echo OK: " + autoRes.deviceName + L" (" + autoRes.reason + L")";
            SetWindowTextW(st->hwndAutoInfo, msg.c_str());
        } else {
            SetWindowTextW(st->hwndAutoInfo, L"ECHO GUARD: No silent output on this PC — click 'Get VB-Cable (Free)'");
        }
    } else if (wasapiIdx > 0 && wasapiIdx < static_cast<int>(st->wasapiDevices.size())) {
        if (st->wasapiDevices[wasapiIdx].isDefault) {
            SetWindowTextW(st->hwndAutoInfo, L"WARNING: Same as Windows Default — may cause double audio / echo!");
        } else {
            SetWindowTextW(st->hwndAutoInfo, L"Safe: Different from Windows Default (Zero Echo).");
        }
    }
}

static void PopulateWasapiCombo(PanelState* st, const std::wstring& selectedId) {
    SendMessageW(st->hwndWasapi, CB_RESETCONTENT, 0, 0);
    st->wasapiDevices = EnumerateWasapiPlaybackEndpoints();
    int selWasapi = 0;
    for (size_t i = 0; i < st->wasapiDevices.size(); ++i) {
        SendMessageW(st->hwndWasapi, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(st->wasapiDevices[i].name.c_str()));
        if (st->wasapiDevices[i].id == selectedId) {
            selWasapi = static_cast<int>(i);
        }
    }
    SendMessageW(st->hwndWasapi, CB_SETCURSEL, selWasapi, 0);
    UpdateAutoInfoLabel(st);
}

static void RefreshStatusText(PanelState* st) {
    if (!st || !st->driver) return;
    auto live = st->driver->getLiveInfo();
    std::wostringstream oss;
    if (live.targetLoaded) {
        double outMs = (live.sampleRate > 0.0 && live.outputLatency > 0)
                           ? (live.outputLatency * 1000.0 / live.sampleRate)
                           : 0.0;
        oss << L"Native ASIO: " << live.targetDriverName
            << L"  |  " << static_cast<int>(live.sampleRate) << L" Hz"
            << L"  |  Buf: " << live.bufferSize << L" smp";
        if (outMs > 0.0) {
            oss << L"  (" << std::fixed << std::setprecision(1) << outMs << L" ms)";
        }
        oss << L"\r\n" << live.tapStats.statusText;
        if (live.tapStats.running) {
            float peak = (std::max)(live.tapStats.peakL, live.tapStats.peakR);
            double peakDb = (peak > 1e-5f) ? (20.0 * std::log10(peak)) : -96.0;
            oss << L"  |  Peak: " << std::fixed << std::setprecision(1) << peakDb << L" dBFS";
        }
    } else {
        oss << L"Target ASIO driver not loaded. Select your interface above and click Apply.";
    }
    SetWindowTextW(st->hwndStatus, oss.str().c_str());
}

static void ApplyPanelSettings(PanelState* st, HWND hwnd) {
    if (!st || !st->driver) return;
    StreamAsioConfig cfg = st->driver->getConfig();
    bool targetChanged = false;

    int asioIdx = static_cast<int>(SendMessageW(st->hwndAsio, CB_GETCURSEL, 0, 0));
    if (asioIdx >= 0 && asioIdx < static_cast<int>(st->asioDrivers.size())) {
        if (cfg.targetAsioClsid != st->asioDrivers[asioIdx].clsidStr) {
            targetChanged = true;
        }
        cfg.targetAsioName = st->asioDrivers[asioIdx].name;
        cfg.targetAsioClsid = st->asioDrivers[asioIdx].clsidStr;
    }

    int wasapiIdx = static_cast<int>(SendMessageW(st->hwndWasapi, CB_GETCURSEL, 0, 0));
    if (wasapiIdx >= 0 && wasapiIdx < static_cast<int>(st->wasapiDevices.size())) {
        cfg.wasapiDeviceId = st->wasapiDevices[wasapiIdx].id;
    }

    int chIdx = static_cast<int>(SendMessageW(st->hwndChPair, CB_GETCURSEL, 0, 0));
    if (chIdx >= 0) {
        cfg.tapChannelStart = chIdx * 2;
    }

    cfg.tapEnabled = (SendMessageW(st->hwndTapChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.softLimiter = (SendMessageW(st->hwndLimChk, BM_GETCHECK, 0, 0) == BST_CHECKED);

    int sliderPos = static_cast<int>(SendMessageW(st->hwndGainSlider, TBM_GETPOS, 0, 0));
    cfg.tapGainDb = (sliderPos - 240) / 10.0f;

    st->driver->applyConfig(cfg, true);
    UpdateAutoInfoLabel(st);
    RefreshStatusText(st);

    if (targetChanged) {
        MessageBoxW(hwnd,
                    L"Target Hardware ASIO driver updated.\nIf your DAW does not automatically reload the driver, please re-select StreamASIO in your DAW's Audio Settings.",
                    L"StreamASIO", MB_OK | MB_ICONINFORMATION);
    }
}

static LRESULT CALLBACK ControlPanelWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PanelState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = reinterpret_cast<PanelState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            st->fontNormal = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            st->fontBold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                       CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

            const int margin = 16;
            const int width = 480;
            int y = 14;

            auto makeLabel = [&](const wchar_t* text, int x, int yy, int w, int h, bool bold = false) {
                HWND hCtrl = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                                             x, yy, w, h, hwnd, nullptr, g_hInstance, nullptr);
                SetFontAll(hCtrl, bold ? st->fontBold : st->fontNormal);
                return hCtrl;
            };

            makeLabel(L"1. Native Hardware ASIO Passthrough (0 ms Added Latency)", margin, y, width, 20, true);
            y += 24;

            st->hwndAsio = CreateWindowExW(0, L"COMBOBOX", L"",
                                           WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                           margin, y, 310, 200, hwnd, reinterpret_cast<HMENU>(IDC_ASIO_COMBO), g_hInstance, nullptr);
            SetFontAll(st->hwndAsio, st->fontNormal);

            HWND btnHw = CreateWindowExW(0, L"BUTTON", L"Open Hardware Panel",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         margin + 320, y - 1, 160, 26, hwnd, reinterpret_cast<HMENU>(IDC_BTN_HW_PANEL), g_hInstance, nullptr);
            SetFontAll(btnHw, st->fontNormal);
            y += 38;

            makeLabel(L"2. Stream / Screen Share Tap (Auto Zero-Echo for Discord / OBS)", margin, y, width, 20, true);
            y += 24;

            st->hwndTapChk = CreateWindowExW(0, L"BUTTON", L"Enable WASAPI Stream Tap (inside DAW process)",
                                             WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                             margin, y, width, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_TAP_ENABLE), g_hInstance, nullptr);
            SetFontAll(st->hwndTapChk, st->fontNormal);
            y += 26;

            makeLabel(L"Stream Output Endpoint (leave on Auto for Zero-Echo):", margin, y, width, 18);
            y += 20;

            st->hwndWasapi = CreateWindowExW(0, L"COMBOBOX", L"",
                                             WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                             margin, y, 390, 240, hwnd, reinterpret_cast<HMENU>(IDC_WASAPI_COMBO), g_hInstance, nullptr);
            SetFontAll(st->hwndWasapi, st->fontNormal);

            HWND btnRefresh = CreateWindowExW(0, L"BUTTON", L"Refresh",
                                              WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                              margin + 398, y - 1, 82, 26, hwnd, reinterpret_cast<HMENU>(IDC_BTN_REFRESH), g_hInstance, nullptr);
            SetFontAll(btnRefresh, st->fontNormal);
            y += 28;

            st->hwndAutoInfo = makeLabel(L"", margin, y, width, 20);
            y += 26;

            makeLabel(L"Tap Output Pair:", margin, y + 3, 115, 20);
            st->hwndChPair = CreateWindowExW(0, L"COMBOBOX", L"",
                                             WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                             margin + 120, y, 120, 160, hwnd, reinterpret_cast<HMENU>(IDC_CHANNEL_COMBO), g_hInstance, nullptr);
            SetFontAll(st->hwndChPair, st->fontNormal);

            st->hwndLimChk = CreateWindowExW(0, L"BUTTON", L"Soft Limiter (Stream Only)",
                                             WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                             margin + 260, y + 2, 220, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_LIMITER), g_hInstance, nullptr);
            SetFontAll(st->hwndLimChk, st->fontNormal);
            y += 32;

            makeLabel(L"Stream Gain:", margin, y + 4, 90, 20);
            st->hwndGainSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                                                 WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                                                 margin + 92, y, 305, 26, hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_GAIN), g_hInstance, nullptr);
            SendMessageW(st->hwndGainSlider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 360));

            st->hwndGainVal = makeLabel(L"+0.0 dB", margin + 405, y + 4, 75, 20);
            y += 36;

            st->hwndStatus = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"",
                                             WS_CHILD | WS_VISIBLE | SS_LEFT,
                                             margin, y, width, 44, hwnd, reinterpret_cast<HMENU>(IDC_LBL_STATUS), g_hInstance, nullptr);
            SetFontAll(st->hwndStatus, st->fontNormal);
            y += 56;

            HWND btnVbCable = CreateWindowExW(0, L"BUTTON", L"Get VB-Cable (Free)",
                                              WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                              margin, y, 155, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_VBCABLE), g_hInstance, nullptr);
            SetFontAll(btnVbCable, st->fontNormal);

            HWND btnApply = CreateWindowExW(0, L"BUTTON", L"Apply & Save",
                                            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                            margin + 270, y, 100, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_APPLY), g_hInstance, nullptr);
            SetFontAll(btnApply, st->fontNormal);

            HWND btnClose = CreateWindowExW(0, L"BUTTON", L"Close",
                                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                            margin + 380, y, 100, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_CLOSE), g_hInstance, nullptr);
            SetFontAll(btnClose, st->fontNormal);

            // Populate data
            auto cfg = st->driver->getConfig();
            st->asioDrivers = EnumerateInstalledAsioDrivers();
            int selAsio = 0;
            for (size_t i = 0; i < st->asioDrivers.size(); ++i) {
                SendMessageW(st->hwndAsio, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(st->asioDrivers[i].name.c_str()));
                if (st->asioDrivers[i].clsidStr == cfg.targetAsioClsid) {
                    selAsio = static_cast<int>(i);
                }
            }
            if (!st->asioDrivers.empty()) {
                SendMessageW(st->hwndAsio, CB_SETCURSEL, selAsio, 0);
            }

            PopulateWasapiCombo(st, cfg.wasapiDeviceId.empty() ? L"AUTO" : cfg.wasapiDeviceId);

            auto live = st->driver->getLiveInfo();
            long pairs = (std::max)(1L, (live.numOutputChannels + 1) / 2);
            if (pairs > 16) pairs = 16;
            for (long p = 0; p < pairs; ++p) {
                std::wostringstream oss;
                oss << L"Out " << (p * 2 + 1) << L"-" << (p * 2 + 2);
                SendMessageW(st->hwndChPair, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(oss.str().c_str()));
            }
            int selPair = (cfg.tapChannelStart / 2);
            if (selPair < 0 || selPair >= pairs) selPair = 0;
            SendMessageW(st->hwndChPair, CB_SETCURSEL, selPair, 0);

            SendMessageW(st->hwndTapChk, BM_SETCHECK, cfg.tapEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(st->hwndLimChk, BM_SETCHECK, cfg.softLimiter ? BST_CHECKED : BST_UNCHECKED, 0);

            int sliderPos = static_cast<int>(std::lround(cfg.tapGainDb * 10.0f)) + 240;
            sliderPos = (std::max)(0, (std::min)(360, sliderPos));
            SendMessageW(st->hwndGainSlider, TBM_SETPOS, TRUE, sliderPos);
            UpdateGainLabel(st);
            RefreshStatusText(st);

            SetTimer(hwnd, 1, 150, nullptr);
            return 0;
        }

        case WM_HSCROLL:
            if (st && reinterpret_cast<HWND>(lParam) == st->hwndGainSlider) {
                UpdateGainLabel(st);
            }
            return 0;

        case WM_TIMER:
            RefreshStatusText(st);
            return 0;

        case WM_COMMAND:
            if (!st) break;
            if (LOWORD(wParam) == IDC_WASAPI_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
                UpdateAutoInfoLabel(st);
                return 0;
            }
            switch (LOWORD(wParam)) {
                case IDC_BTN_HW_PANEL:
                    st->driver->openHardwareControlPanel();
                    break;
                case IDC_BTN_REFRESH: {
                    auto cfg = st->driver->getConfig();
                    PopulateWasapiCombo(st, cfg.wasapiDeviceId.empty() ? L"AUTO" : cfg.wasapiDeviceId);
                    break;
                }
                case IDC_BTN_VBCABLE:
                    ShellExecuteW(hwnd, L"open", L"https://vb-audio.com/Cable/", nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                case IDC_BTN_APPLY:
                    ApplyPanelSettings(st, hwnd);
                    break;
                case IDC_BTN_CLOSE:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (st) {
                if (st->fontNormal) DeleteObject(st->fontNormal);
                if (st->fontBold) DeleteObject(st->fontBold);
                st->closed = true;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static std::atomic<HWND> s_openPanelHwnd{nullptr};

} // namespace

void ShowStreamAsioControlPanel(StreamASIO* driver, HWND parentHwnd) {
    HWND existing = s_openPanelHwnd.load(std::memory_order_acquire);
    if (existing && IsWindow(existing)) {
        SetForegroundWindow(existing);
        return;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    static constexpr const wchar_t* CLASS_NAME = L"StreamASIOControlPanelWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ControlPanelWndProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = CLASS_NAME;
    RegisterClassExW(&wc);

    PanelState state;
    state.driver = driver;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT rc{0, 0, 512, 404};
    AdjustWindowRectEx(&rc, style, FALSE, 0);

    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int x = (screenW - winW) / 2;
    int y = (screenH - winH) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        CLASS_NAME,
        L"StreamASIO v1.2 — Zero-Latency Hardware ASIO + Auto Zero-Echo Tap",
        style,
        x, y, winW, winH,
        parentHwnd,
        nullptr,
        g_hInstance,
        &state
    );

    if (!hwnd) return;
    s_openPanelHwnd.store(hwnd, std::memory_order_release);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (!state.closed) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            // Re-post WM_QUIT so we never swallow the DAW's own shutdown message
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (gm < 0) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    s_openPanelHwnd.store(nullptr, std::memory_order_release);
}
