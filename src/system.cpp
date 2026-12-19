// Sound (Core Audio), Wi-Fi (Native Wifi API), Ethernet (IP Helper) and radio switches (WinRT).
#define NOMINMAX
#include <winsock2.h>   // before windows.h (via system.h)
#include "system.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <propvarutil.h>
#include <wlanapi.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "wlanapi.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "windowsapp.lib")

using std::wstring;
using std::vector;

static HWND gNotify;
static UINT gMsg;
static void Post(SysEvent e) { if (gNotify) PostMessageW(gNotify, gMsg, e, 0); }

// ===================================================================== sound
static const PROPERTYKEY PK_DeviceFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

// Undocumented but stable since Windows 7; it is how every "switch output device" tool works.
struct DECLSPEC_UUID("f8679f50-850a-41cf-9c72-430f290290c8") IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
static const CLSID CLSID_PolicyConfigClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };

static IMMDeviceEnumerator* gEnum;
static IAudioEndpointVolume* gVol;
static wstring gDevName;

struct VolCallback : IAudioEndpointVolumeCallback {
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (r == __uuidof(IUnknown) || r == __uuidof(IAudioEndpointVolumeCallback)) { *p = this; return S_OK; }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // static lifetime
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override { Post(SYS_AUDIO); return S_OK; }
};
struct DevCallback : IMMNotificationClient {
    STDMETHODIMP QueryInterface(REFIID r, void** p) override {
        if (r == __uuidof(IUnknown) || r == __uuidof(IMMNotificationClient)) { *p = this; return S_OK; }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { Post(SYS_AUDIODEV); return S_OK; }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { Post(SYS_AUDIODEV); return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { Post(SYS_AUDIODEV); return S_OK; }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow f, ERole r, LPCWSTR) override {
        if (f == eRender && r == eConsole) Post(SYS_AUDIODEV);
        return S_OK;
    }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};
static VolCallback gVolCb;
static DevCallback gDevCb;

static wstring DeviceName(IMMDevice* d) {
    wstring r;
    IPropertyStore* ps;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT v; PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PK_DeviceFriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) r = v.pwszVal;
        PropVariantClear(&v);
        ps->Release();
    }
    return r;
}

void AudioRebind() {
    if (gVol) { gVol->UnregisterControlChangeNotify(&gVolCb); gVol->Release(); gVol = nullptr; }
    gDevName.clear();
    if (!gEnum) return;
    IMMDevice* d;
    if (SUCCEEDED(gEnum->GetDefaultAudioEndpoint(eRender, eConsole, &d))) {
        if (SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&gVol))) gVol->RegisterControlChangeNotify(&gVolCb);
        gDevName = DeviceName(d);
        d->Release();
    }
}

AudioState AudioGet() {
    AudioState s;
    if (!gVol) return s;
    BOOL m = FALSE;
    s.ok = SUCCEEDED(gVol->GetMasterVolumeLevelScalar(&s.volume)) && SUCCEEDED(gVol->GetMute(&m));
    s.muted = m != FALSE;
    s.device = gDevName;
    return s;
}
void AudioSetVolume(float v) {
    if (!gVol) return;
    gVol->SetMasterVolumeLevelScalar(std::clamp(v, 0.f, 1.f), nullptr);
    BOOL m = FALSE;
    if (v > 0 && SUCCEEDED(gVol->GetMute(&m)) && m) gVol->SetMute(FALSE, nullptr);   // like Windows: raising volume unmutes
}
void AudioSetMute(bool m) { if (gVol) gVol->SetMute(m, nullptr); }

vector<AudioDevice> AudioDevices() {
    vector<AudioDevice> out;
    if (!gEnum) return out;
    wstring def;
    IMMDevice* d;
    if (SUCCEEDED(gEnum->GetDefaultAudioEndpoint(eRender, eConsole, &d))) {
        LPWSTR id;
        if (SUCCEEDED(d->GetId(&id))) { def = id; CoTaskMemFree(id); }
        d->Release();
    }
    IMMDeviceCollection* c;
    if (SUCCEEDED(gEnum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c))) {
        UINT n = 0;
        c->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            if (FAILED(c->Item(i, &d))) continue;
            LPWSTR id;
            if (SUCCEEDED(d->GetId(&id))) {
                AudioDevice a;
                a.id = id; a.name = DeviceName(d); a.isDefault = a.id == def;
                out.push_back(a);
                CoTaskMemFree(id);
            }
            d->Release();
        }
        c->Release();
    }
    return out;
}

bool AudioSetDefault(const wstring& id) {
    IPolicyConfig* pc;
    if (FAILED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), (void**)&pc))) return false;
    bool ok = SUCCEEDED(pc->SetDefaultEndpoint(id.c_str(), eConsole));
    pc->SetDefaultEndpoint(id.c_str(), eMultimedia);
    pc->SetDefaultEndpoint(id.c_str(), eCommunications);
    pc->Release();
    return ok;
}

// ===================================================================== Wi-Fi
static HANDLE gWlan;
static GUID gWifiIf;
static bool gHasWifi;
static std::atomic<bool> gReenum{ true };

static void WINAPI WlanCallback(PWLAN_NOTIFICATION_DATA d, PVOID) {
    if (d->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM) {
        switch (d->NotificationCode) {
        case wlan_notification_acm_scan_complete:
        case wlan_notification_acm_scan_list_refresh:
        case wlan_notification_acm_network_available:
            Post(SYS_WIFILIST);
            break;
        case wlan_notification_acm_interface_arrival:
        case wlan_notification_acm_interface_removal:
            gReenum = true;
            Post(SYS_NET);
            break;
        case wlan_notification_acm_connection_complete:
        case wlan_notification_acm_disconnected:
            Post(SYS_NET);
            Post(SYS_WIFILIST);
            break;
        }
    } else if (d->NotificationSource == WLAN_NOTIFICATION_SOURCE_MSM) {
        switch (d->NotificationCode) {
        case wlan_notification_msm_signal_quality_change:
        case wlan_notification_msm_connected:
        case wlan_notification_msm_disconnected:
        case wlan_notification_msm_radio_state_change:
            Post(SYS_NET);
            break;
        }
    }
}

static void EnumWifi() {
    gHasWifi = false;
    WLAN_INTERFACE_INFO_LIST* l = nullptr;
    if (gWlan && WlanEnumInterfaces(gWlan, nullptr, &l) == ERROR_SUCCESS) {
        if (l->dwNumberOfItems) { gWifiIf = l->InterfaceInfo[0].InterfaceGuid; gHasWifi = true; }
        WlanFreeMemory(l);
    }
}

static wstring SsidText(const DOT11_SSID& s) {
    if (!s.uSSIDLength) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char*)s.ucSSID, (int)s.uSSIDLength, nullptr, 0);
    wstring r(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, (const char*)s.ucSSID, (int)s.uSSIDLength, &r[0], n);
    return r;
}

static bool Virtualish(const wchar_t* d) {
    static const wchar_t* bad[] = { L"Virtual", L"Hyper-V", L"VMware", L"VirtualBox", L"Bluetooth", L"TAP", L"VPN", L"Loopback",
                                    L"WAN Miniport", L"Npcap", L"Wintun", L"WireGuard", L"ZeroTier", L"Tailscale", L"Kernel Debug" };
    for (auto b : bad) if (wcsstr(d, b)) return true;
    return false;
}

NetState NetGet() {
    NetState s;
    if (gWlan) {
        if (gReenum.exchange(false)) EnumWifi();
        if (gHasWifi) {
            s.hasWifi = true;
            DWORD sz = 0;
            WLAN_OPCODE_VALUE_TYPE t;
            WLAN_RADIO_STATE* rs = nullptr;
            s.wifiOn = true;
            if (WlanQueryInterface(gWlan, &gWifiIf, wlan_intf_opcode_radio_state, nullptr, &sz, (void**)&rs, &t) == ERROR_SUCCESS) {
                s.wifiOn = false;
                for (DWORD i = 0; i < rs->dwNumberOfPhys; i++)
                    if (rs->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on && rs->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on) s.wifiOn = true;
                WlanFreeMemory(rs);
            }
            WLAN_CONNECTION_ATTRIBUTES* ca = nullptr;
            if (WlanQueryInterface(gWlan, &gWifiIf, wlan_intf_opcode_current_connection, nullptr, &sz, (void**)&ca, &t) == ERROR_SUCCESS) {
                if (ca->isState == wlan_interface_state_connected) {
                    s.wifiConnected = true;
                    s.ssid = SsidText(ca->wlanAssociationAttributes.dot11Ssid);
                    s.signal = (int)ca->wlanAssociationAttributes.wlanSignalQuality;
                }
                WlanFreeMemory(ca);
            }
        }
    }
    MIB_IF_TABLE2* tbl = nullptr;
    if (GetIfTable2(&tbl) == NO_ERROR) {
        for (ULONG i = 0; i < tbl->NumEntries; i++) {
            const MIB_IF_ROW2& r = tbl->Table[i];
            if (r.Type != IF_TYPE_ETHERNET_CSMACD || !r.InterfaceAndOperStatusFlags.HardwareInterface || r.InterfaceAndOperStatusFlags.FilterInterface) continue;
            if (Virtualish(r.Description)) continue;
            s.hasEthernet = true;
            if (r.OperStatus == IfOperStatusUp && r.MediaConnectState == MediaConnectStateConnected) {
                s.ethernetUp = true;
                s.ethernetSpeed = std::max<unsigned long long>(s.ethernetSpeed, r.ReceiveLinkSpeed);
            }
        }
        FreeMibTable(tbl);
    }
    return s;
}

vector<WifiNetwork> WifiNetworks() {
    vector<WifiNetwork> out;
    if (!gWlan || !gHasWifi) return out;
    WLAN_AVAILABLE_NETWORK_LIST* l = nullptr;
    if (WlanGetAvailableNetworkList(gWlan, &gWifiIf, 0, nullptr, &l) != ERROR_SUCCESS) return out;
    for (DWORD i = 0; i < l->dwNumberOfItems; i++) {
        const WLAN_AVAILABLE_NETWORK& e = l->Network[i];
        if (e.dot11BssType != dot11_BSS_type_infrastructure) continue;
        wstring ssid = SsidText(e.dot11Ssid);
        if (ssid.empty()) continue;   // hidden networks
        auto it = std::find_if(out.begin(), out.end(), [&](const WifiNetwork& w) { return w.ssid == ssid; });
        if (it == out.end()) { out.push_back({ ssid }); it = out.end() - 1; }
        it->signal = std::max(it->signal, (int)e.wlanSignalQuality);
        it->secure = it->secure || e.bSecurityEnabled;
        if (e.strProfileName[0]) it->profile = e.strProfileName;
        if (e.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) it->connected = true;
    }
    WlanFreeMemory(l);
    std::stable_sort(out.begin(), out.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.profile.empty() != b.profile.empty()) return !a.profile.empty();   // known networks next
        return a.signal > b.signal;
    });
    return out;
}

void WifiScan() { if (gWlan && gHasWifi) WlanScan(gWlan, &gWifiIf, nullptr, nullptr, nullptr); }

bool WifiConnect(const WifiNetwork& n) {
    if (!gWlan || !gHasWifi || n.profile.empty()) return false;
    WLAN_CONNECTION_PARAMETERS p = {};
    p.wlanConnectionMode = wlan_connection_mode_profile;
    p.strProfile = n.profile.c_str();
    p.dot11BssType = dot11_BSS_type_infrastructure;
    return WlanConnect(gWlan, &gWifiIf, &p, nullptr) == ERROR_SUCCESS;
}
void WifiDisconnect() { if (gWlan && gHasWifi) WlanDisconnect(gWlan, &gWifiIf, nullptr); }

// ===================================================================== Ethernet changes
static HANDLE gIpNotify;
static void WINAPI IpChanged(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) { Post(SYS_NET); }

// ===================================================================== radios (WinRT, own MTA thread)
namespace wr = winrt::Windows::Devices::Radios;
static std::atomic<int> gRadio[2] = { -2, -2 };
static std::mutex gRadioMx;
static std::deque<std::pair<int, bool>> gRadioCmds;
static HANDLE gRadioWake;
static std::atomic<bool> gRadioQuit;
static HANDLE gRadioThread;

static DWORD WINAPI RadioThread(void*) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        wr::Radio::RequestAccessAsync().get();
        vector<wr::Radio> mine[2];
        vector<std::pair<wr::Radio, winrt::event_token>> subs;
        auto refresh = [&] {
            for (int k = 0; k < 2; k++) {
                int s = -1;
                for (auto& r : mine[k]) {
                    try { s = std::max(s, r.State() == wr::RadioState::On ? 1 : 0); } catch (...) {}
                }
                gRadio[k] = s;
            }
            Post(SYS_RADIO);
        };
        for (auto const& r : wr::Radio::GetRadiosAsync().get()) {
            int k = r.Kind() == wr::RadioKind::WiFi ? RADIO_WIFI : r.Kind() == wr::RadioKind::Bluetooth ? RADIO_BT : -1;
            if (k < 0) continue;
            mine[k].push_back(r);
            subs.push_back({ r, r.StateChanged([&](wr::Radio const&, winrt::Windows::Foundation::IInspectable const&) { refresh(); }) });
        }
        refresh();
        while (!gRadioQuit) {
            WaitForSingleObject(gRadioWake, INFINITE);
            std::deque<std::pair<int, bool>> cmds;
            { std::lock_guard<std::mutex> l(gRadioMx); cmds.swap(gRadioCmds); }
            for (auto& c : cmds)
                for (auto& r : mine[c.first]) {
                    try { r.SetStateAsync(c.second ? wr::RadioState::On : wr::RadioState::Off).get(); } catch (...) {}
                }
            if (!cmds.empty()) refresh();
        }
        for (auto& s : subs) s.first.StateChanged(s.second);
    } catch (...) {
        for (auto& r : gRadio) if (r == -2) r = -1;
        Post(SYS_RADIO);
    }
    winrt::uninit_apartment();
    return 0;
}

void RadioStart() {
    if (gRadioThread) return;
    gRadioWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    gRadioThread = CreateThread(nullptr, 0, RadioThread, nullptr, 0, nullptr);
}
int RadioGet(RadioKind k) { return gRadio[k]; }
void RadioSet(RadioKind k, bool on) {
    RadioStart();
    { std::lock_guard<std::mutex> l(gRadioMx); gRadioCmds.push_back({ k, on }); }
    SetEvent(gRadioWake);
}

// ===================================================================== lifetime
void SysInit(HWND notify, UINT msg) {
    gNotify = notify;
    gMsg = msg;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&gEnum)))) {
        gEnum->RegisterEndpointNotificationCallback(&gDevCb);
        AudioRebind();
    }
    DWORD ver;
    if (WlanOpenHandle(2, nullptr, &ver, &gWlan) == ERROR_SUCCESS) {
        EnumWifi();
        gReenum = false;
        WlanRegisterNotification(gWlan, WLAN_NOTIFICATION_SOURCE_ACM | WLAN_NOTIFICATION_SOURCE_MSM, TRUE, WlanCallback, nullptr, nullptr, nullptr);
    } else gWlan = nullptr;
    NotifyIpInterfaceChange(AF_UNSPEC, IpChanged, nullptr, FALSE, &gIpNotify);
}

void SysShutdown() {
    gNotify = nullptr;
    if (gRadioThread) {
        gRadioQuit = true;
        SetEvent(gRadioWake);
        WaitForSingleObject(gRadioThread, 1500);
        CloseHandle(gRadioThread);
        gRadioThread = nullptr;
    }
    if (gIpNotify) { CancelMibChangeNotify2(gIpNotify); gIpNotify = nullptr; }
    if (gWlan) {
        WlanRegisterNotification(gWlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
        WlanCloseHandle(gWlan, nullptr);
        gWlan = nullptr;
    }
    if (gVol) { gVol->UnregisterControlChangeNotify(&gVolCb); gVol->Release(); gVol = nullptr; }
    if (gEnum) { gEnum->UnregisterEndpointNotificationCallback(&gDevCb); gEnum->Release(); gEnum = nullptr; }
}
