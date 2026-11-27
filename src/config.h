#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct AsioDriverEntry {
    std::wstring name;
    std::wstring clsidStr;
    GUID clsid{};
};

struct StreamAsioConfig {
    std::wstring targetAsioName;     // Name under HKLM\SOFTWARE\ASIO
    std::wstring targetAsioClsid;    // CLSID string of target hardware ASIO driver
    std::wstring wasapiDeviceId = L"AUTO"; // "AUTO" = Auto Zero-Echo Silent Sink, "" = Default, or specific MMDevice ID
    bool tapEnabled = true;          // Send DAW output to WASAPI stream
    bool softLimiter = true;         // Prevent clipping on Discord/OBS feed
    int tapChannelStart = 0;         // 0 = Out 1-2, 2 = Out 3-4, etc.
    float tapGainDb = 0.0f;          // -24.0 to +12.0 dB
};

std::vector<AsioDriverEntry> EnumerateInstalledAsioDrivers();
StreamAsioConfig LoadStreamAsioConfig();
void SaveStreamAsioConfig(const StreamAsioConfig& cfg);
