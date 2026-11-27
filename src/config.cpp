#include "config.h"
#include "asio_abi.h"
#include <objbase.h>
#include <algorithm>
#include <cwctype>

static constexpr const wchar_t* REG_CONFIG_PATH = L"Software\\StreamASIO";

static bool EqualsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

std::vector<AsioDriverEntry> EnumerateInstalledAsioDrivers() {
    std::vector<AsioDriverEntry> drivers;
    HKEY hAsio = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &hAsio) != ERROR_SUCCESS) {
        return drivers;
    }

    DWORD index = 0;
    wchar_t subKeyName[256];
    DWORD subKeyLen = 256;

    while (RegEnumKeyExW(hAsio, index++, subKeyName, &subKeyLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        std::wstring name(subKeyName, subKeyLen);
        subKeyLen = 256;

        HKEY hSub = nullptr;
        if (RegOpenKeyExW(hAsio, name.c_str(), 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
            wchar_t clsidBuf[128] = {};
            DWORD clsidSize = sizeof(clsidBuf);
            DWORD type = 0;
            if (RegQueryValueExW(hSub, L"CLSID", nullptr, &type, reinterpret_cast<LPBYTE>(clsidBuf), &clsidSize) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ)) {
                std::wstring clsidStr(clsidBuf);
                // Never include ourselves to prevent recursive wrapping!
                if (!EqualsIgnoreCase(clsidStr, STREAM_ASIO_CLSID_STR) &&
                    !EqualsIgnoreCase(name, STREAM_ASIO_NAME_W)) {
                    GUID g{};
                    if (SUCCEEDED(CLSIDFromString(clsidStr.c_str(), &g))) {
                        drivers.push_back({name, clsidStr, g});
                    }
                }
            }
            RegCloseKey(hSub);
        }
    }

    RegCloseKey(hAsio);
    return drivers;
}

static std::wstring ReadRegString(HKEY hKey, const wchar_t* valueName) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        return std::wstring(buf);
    }
    return {};
}

static DWORD ReadRegDword(HKEY hKey, const wchar_t* valueName, DWORD defVal) {
    DWORD val = defVal;
    DWORD size = sizeof(val);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS &&
        type == REG_DWORD) {
        return val;
    }
    return defVal;
}

StreamAsioConfig LoadStreamAsioConfig() {
    StreamAsioConfig cfg;
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_CONFIG_PATH, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        cfg.targetAsioName  = ReadRegString(hKey, L"TargetAsioName");
        cfg.targetAsioClsid = ReadRegString(hKey, L"TargetAsioClsid");
        cfg.wasapiDeviceId  = ReadRegString(hKey, L"WasapiDeviceId");
        if (cfg.wasapiDeviceId.empty()) {
            cfg.wasapiDeviceId = L"AUTO";
        }
        cfg.tapEnabled      = ReadRegDword(hKey, L"TapEnabled", 1) != 0;
        cfg.softLimiter     = ReadRegDword(hKey, L"SoftLimiter", 1) != 0;
        cfg.tapChannelStart = static_cast<int>(ReadRegDword(hKey, L"TapChannelStart", 0));
        int gainTenths      = static_cast<int>(ReadRegDword(hKey, L"TapGainTenthsDb", 0));
        cfg.tapGainDb       = static_cast<float>(gainTenths) / 10.0f;
        RegCloseKey(hKey);
    }

    // Smart default: if no target ASIO driver is saved yet, pick the best hardware ASIO driver automatically
    if (cfg.targetAsioClsid.empty()) {
        auto drivers = EnumerateInstalledAsioDrivers();
        // Prefer hardware drivers over generic wrappers like FL Studio ASIO / ASIO4ALL
        const AsioDriverEntry* best = nullptr;
        for (const auto& d : drivers) {
            if (d.name.find(L"FL Studio") == std::wstring::npos &&
                d.name.find(L"ASIO4ALL") == std::wstring::npos &&
                d.name.find(L"FlexASIO") == std::wstring::npos) {
                best = &d;
                // Prefer Zen Go or USB interfaces if present
                if (d.name.find(L"Zen") != std::wstring::npos || d.name.find(L"USB") != std::wstring::npos) {
                    break;
                }
            }
        }
        if (!best && !drivers.empty()) {
            best = &drivers[0];
        }
        if (best) {
            cfg.targetAsioName = best->name;
            cfg.targetAsioClsid = best->clsidStr;
        }
    }

    return cfg;
}

void SaveStreamAsioConfig(const StreamAsioConfig& cfg) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_CONFIG_PATH, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return;
    }

    auto writeStr = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(hKey, name, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto writeDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    writeStr(L"TargetAsioName", cfg.targetAsioName);
    writeStr(L"TargetAsioClsid", cfg.targetAsioClsid);
    writeStr(L"WasapiDeviceId", cfg.wasapiDeviceId);
    writeDword(L"TapEnabled", cfg.tapEnabled ? 1 : 0);
    writeDword(L"SoftLimiter", cfg.softLimiter ? 1 : 0);
    writeDword(L"TapChannelStart", static_cast<DWORD>(cfg.tapChannelStart));
    writeDword(L"TapGainTenthsDb", static_cast<DWORD>(static_cast<int>(cfg.tapGainDb * 10.0f)));

    RegCloseKey(hKey);
}
