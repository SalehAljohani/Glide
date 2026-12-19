// Sound, network and radio state for the dock's control section.
// Everything is event-driven: Windows calls us back on a change and we post `msg` to the
// notify window with one of the SysEvent values in wParam. Nothing here polls.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

enum SysEvent { SYS_AUDIO = 1, SYS_AUDIODEV, SYS_NET, SYS_WIFILIST, SYS_RADIO };

void SysInit(HWND notify, UINT msg);
void SysShutdown();

// ---- sound (default output device)
struct AudioState { bool ok = false; float volume = 0; bool muted = false; std::wstring device; };
struct AudioDevice { std::wstring id, name; bool isDefault = false; };
AudioState AudioGet();
void AudioRebind();                                  // call on SYS_AUDIODEV
void AudioSetVolume(float v);                        // 0..1
void AudioSetMute(bool m);
std::vector<AudioDevice> AudioDevices();
bool AudioSetDefault(const std::wstring& id);

// ---- network
struct NetState {
    bool hasWifi = false, wifiOn = false, wifiConnected = false;
    std::wstring ssid;
    int signal = 0;                                  // 0..100
    bool hasEthernet = false, ethernetUp = false;
    unsigned long long ethernetSpeed = 0;            // bits per second
};
struct WifiNetwork { std::wstring ssid, profile; int signal = 0; bool secure = false, connected = false; };
NetState NetGet();
std::vector<WifiNetwork> WifiNetworks();             // cached scan results, best first
void WifiScan();                                     // SYS_WIFILIST arrives when done
bool WifiConnect(const WifiNetwork& n);              // only networks with a saved profile
void WifiDisconnect();

// ---- radios (Wi-Fi / Bluetooth on-off switches)
enum RadioKind { RADIO_WIFI = 0, RADIO_BT = 1 };
void RadioStart();                                   // lazy: starts the watcher thread once
int RadioGet(RadioKind k);                           // -2 loading, -1 none, 0 off, 1 on
void RadioSet(RadioKind k, bool on);                 // async, SYS_RADIO follows
