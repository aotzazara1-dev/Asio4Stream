# Asio4Stream (StreamASIO v1.2)

Zero-Latency Hardware ASIO Proxy + Auto Zero-Echo WASAPI Stream Tap for Windows (x64).

Use your Audio Interface's **native ASIO driver at 100% original quality & 0.00 ms added latency** while simultaneously streaming your DAW audio cleanly to **Discord (Application Screen Share)** and **OBS (Application Audio Capture)** — without FL Studio ASIO, resampling, or double-monitoring echo.

```
                     DAW (Ableton / Cubase / FL / Reaper)
                                      │
                                      ▼
                    ┌───────────────────────────────────┐
                    │      StreamASIO_x64.dll (COM)     │
                    │     (Runs inside DAW Process)     │
                    └─────────────────┬─────────────────┘
                                      │
          ┌───────────────────────────┴───────────────────────────┐
          │ (1) 1:1 Passthrough (Real-time Thread)                │ (2) Lock-free SPSC Ring Buffer (< 5 µs)
          ▼                                                       ▼
  Native Hardware ASIO                                    WASAPI Shared Tap (Auto Zero-Echo)
  • 0.00 ms added latency                                 • Routes to an unused/silent endpoint
  • 100% bit-perfect audio & direct mic/instrument inputs • Discord Screen Share / OBS captures it cleanly
                                                          • Zero double-monitoring echo in headphones
```

## Features
- **0.00 ms Added Latency Passthrough**: Direct 1:1 forwarding to your hardware interface's native ASIO driver (inputs & outputs untouched).
- **Auto Zero-Echo Endpoint Selector**: Automatically picks a silent non-default WASAPI endpoint (`VB-Cable` / `Virtual Sink` → `Digital S/PDIF` → `Spare Interface WDM Channels` → `Monitor HDMI`).
- **Echo Guard**: If a PC has only 1 playback device, automatically blocks double-audio echo and provides a 1-click **Get VB-Cable (Free)** button in the Control Panel.
- **Built-in Control Panel**: Switch hardware ASIO driver, open your hardware ASIO panel, choose tapped output pair (`Out 1-2`, `Out 3-4`, etc.), adjust stream gain (`-24 dB` to `+12 dB`), and toggle the stream-only Soft Limiter.
- **Zero External Dependencies**: Statically linked C++20 Win32 DLL (~315 KB).

## Quick Install (No Build Required)
1. Download / clone this repository.
2. Double-click `Install_StreamASIO.bat` (auto-elevates to Administrator and registers `dist\StreamASIO_x64.dll`).
3. Open your DAW → Audio Settings → select **`StreamASIO`**.
4. Click **Control Panel** to verify your Hardware ASIO Interface (default `Stream Output Endpoint` is `Auto (Zero-Echo Recommended)`).
5. Share your DAW window on **Discord** or add **Application Audio Capture** in **OBS**.

## Uninstall
Close all DAWs and double-click `Uninstall_StreamASIO.bat`.

## Build from Source (Windows x64)
Requires **Visual Studio 2022 (C++ Desktop / Build Tools)** and **CMake 3.20+**:
```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
.\build\Release\StreamASIO_Check.exe .\build\Release\StreamASIO_x64.dll
```
