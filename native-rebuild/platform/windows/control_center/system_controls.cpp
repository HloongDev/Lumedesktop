#include <winsock2.h>
#include <ws2ipdef.h>
#include <iptypes.h>
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/control_center/tray_chevron.h"
#include "platform/windows/control_center/tray_geometry.h"
#include "platform/windows/silent_privacy.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <dwmapi.h>
#include <wlanapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <uiautomation.h>
#include <wbemidl.h>
#include <iphlpapi.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace lume::platform::windows::control_center {
namespace {
using winrt::com_ptr;
namespace Radios = winrt::Windows::Devices::Radios;
namespace Operators = winrt::Windows::Networking::NetworkOperators;
namespace Connectivity = winrt::Windows::Networking::Connectivity;

// --- radios ---------------------------------------------------------------
std::vector<Radios::Radio> AllRadios() {
    std::vector<Radios::Radio> out;
    try {
        const auto operation = Radios::Radio::GetRadiosAsync();
        const auto status = operation.wait_for(std::chrono::seconds(2));
        if (status == winrt::Windows::Foundation::AsyncStatus::Completed) {
            for (auto radio : operation.GetResults()) out.push_back(radio);
        } else if (status == winrt::Windows::Foundation::AsyncStatus::Started) {
            operation.Cancel();
        }
    } catch (...) {}
    return out;
}
bool Wireless(Radios::RadioKind kind) {
    return kind == Radios::RadioKind::WiFi || kind == Radios::RadioKind::Bluetooth || kind == Radios::RadioKind::MobileBroadband;
}
template <typename AsyncOperation>
bool CompleteWithin(AsyncOperation& operation, std::chrono::seconds timeout) {
    try {
        if (operation.wait_for(timeout) == winrt::Windows::Foundation::AsyncStatus::Completed) return true;
        if (operation.Status() == winrt::Windows::Foundation::AsyncStatus::Started) operation.Cancel();
    } catch (...) {}
    return false;
}
bool SetState(Radios::Radio& radio, bool on) {
    try {
        auto operation = radio.SetStateAsync(on ? Radios::RadioState::On : Radios::RadioState::Off);
        return CompleteWithin(operation, std::chrono::seconds(3)) &&
               operation.GetResults() == Radios::RadioAccessStatus::Allowed;
    } catch (...) { return false; }
}
// Radios turned off by Lume's airplane mode, restored when it is switched off.
std::set<std::wstring> airplaneRestore;

// --- Wi-Fi network ----------------------------------------------------------
void ReadWifi(State& state) {
    if (!HasExistingCapabilityAccess(L"wiFiControl")) return;
    HANDLE handle = nullptr;
    DWORD version = 0;
    if (WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) return;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems && state.ssid.empty(); ++i) {
            if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attributes = nullptr;
            if (WlanQueryInterface(handle, &list->InterfaceInfo[i].InterfaceGuid, wlan_intf_opcode_current_connection, nullptr,
                                   &size, reinterpret_cast<void**>(&attributes), nullptr) != ERROR_SUCCESS || !attributes) continue;
            const auto& ssid = attributes->wlanAssociationAttributes.dot11Ssid;
            const std::string bytes(reinterpret_cast<const char*>(ssid.ucSSID), std::min<ULONG>(ssid.uSSIDLength, 32));
            const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
            std::wstring name(static_cast<std::size_t>(std::max(length, 0)), L'\0');
            if (length > 0) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), name.data(), length);
            state.ssid = name;
            state.signal = static_cast<int>(attributes->wlanAssociationAttributes.wlanSignalQuality);
            WlanFreeMemory(attributes);
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(handle, nullptr);
}
void ReadAdapters(State& state) {
    ULONG bytes = 16 * 1024;
    std::vector<unsigned char> buffer(bytes);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                                 nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &bytes);
        if (result == ERROR_BUFFER_OVERFLOW) { buffer.resize(bytes); continue; }
        if (result != NO_ERROR) return;
        state.wifiAdapter=false;
        for (auto* adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter; adapter = adapter->Next) {
            if(adapter->IfType==IF_TYPE_IEEE80211) state.wifiAdapter=true;
            if (adapter->OperStatus == IfOperStatusUp && adapter->IfType == IF_TYPE_ETHERNET_CSMACD && adapter->FirstUnicastAddress)
                state.ethernet=true;
        }
        return;
    }
}

// --- mobile hotspot -------------------------------------------------------
std::optional<Operators::NetworkOperatorTetheringManager> Tethering(std::wstring& reason) {
    try {
        const auto profile = Connectivity::NetworkInformation::GetInternetConnectionProfile();
        if (!profile) { reason = L"no-network"; return std::nullopt; }
        const auto capability = Operators::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile);
        if (capability != Operators::TetheringCapability::Enabled) {
            reason = capability == Operators::TetheringCapability::DisabledByGroupPolicy ? L"policy" :
                     capability == Operators::TetheringCapability::DisabledByHardwareLimitation ? L"hardware" : L"unsupported";
            return std::nullopt;
        }
        return Operators::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
    } catch (...) { reason = L"unsupported"; return std::nullopt; }
}

// --- audio ------------------------------------------------------------------
// Undocumented but stable since Windows 7; the only way to change the
// default output device. Used only for SetDefaultEndpoint.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
constexpr CLSID PolicyConfigClient{0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
com_ptr<IMMDeviceEnumerator> Devices() {
    com_ptr<IMMDeviceEnumerator> devices;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put()));
    return devices;
}
com_ptr<IAudioEndpointVolume> Endpoint() {
    com_ptr<IAudioEndpointVolume> endpoint;
    com_ptr<IMMDevice> device;
    if (const auto devices = Devices(); devices && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put())))
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, endpoint.put_void());
    return endpoint;
}
std::wstring DeviceId(IMMDevice* device) {
    LPWSTR id = nullptr;
    std::wstring out;
    if (SUCCEEDED(device->GetId(&id)) && id) out = id;
    CoTaskMemFree(id);
    return out;
}
void ReadAudio(State& state) {
    const auto devices = Devices();
    if (!devices) return;
    com_ptr<IMMDevice> current;
    if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, current.put()))) state.output = DeviceId(current.get());
    com_ptr<IMMDeviceCollection> all;
    UINT count = 0;
    if (SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, all.put())) && SUCCEEDED(all->GetCount(&count)))
        for (UINT i = 0; i < count && i < 32; ++i) {
            com_ptr<IMMDevice> device;
            com_ptr<IPropertyStore> properties;
            if (FAILED(all->Item(i, device.put())) || FAILED(device->OpenPropertyStore(STGM_READ, properties.put()))) continue;
            PROPVARIANT name;
            PropVariantInit(&name);
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
                state.outputs.push_back({DeviceId(device.get()), name.pwszVal});
            PropVariantClear(&name);
        }
    if (const auto endpoint = Endpoint()) {
        float level = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(endpoint->GetMute(&muted))) {
            state.audioAvailable = true;
            state.volume = static_cast<int>(std::lround(level * 100));
            state.muted = muted != FALSE;
        }
    }
}

// --- brightness -------------------------------------------------------------
struct DisplayInfo {
    std::wstring device, name;
    bool internal = false;
};
std::vector<DisplayInfo> ActiveDisplays() {
    std::vector<DisplayInfo> out;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return out;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) return out;
    paths.resize(pathCount);
    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        DisplayInfo info;
        info.device = source.viewGdiDeviceName;
        if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) info.name = target.monitorFriendlyDeviceName;
        const auto tech = path.targetInfo.outputTechnology;
        info.internal = tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                        tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
        if (info.name.empty()) info.name = info.internal ? L"内置显示器" : info.device.substr(info.device.find_last_of(L'\\') + 1);
        if (std::none_of(out.begin(), out.end(), [&](const auto& d) { return d.device == info.device; })) out.push_back(info);
    }
    return out;
}
HMONITOR MonitorFor(const std::wstring& device) {
    struct Search { const std::wstring* device; HMONITOR found = nullptr; } search{&device};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) && *s.device == info.szDevice) { s.found = monitor; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
// DDC/CI over the monitor cable: external displays.
template <typename F> bool WithPhysical(const std::wstring& device, F&& use) {
    const auto monitor = MonitorFor(device);
    DWORD count = 0;
    if (!monitor || !GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || !count || count > 8) return false;
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, physical.data())) return false;
    const bool ok = use(physical[0].hPhysicalMonitor);
    DestroyPhysicalMonitors(count, physical.data());
    return ok;
}
std::optional<int> DdcRead(const std::wstring& device) {
    int percent = -1;
    WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) return false;
        percent = static_cast<int>(std::lround(100.0 * (current - minimum) / (maximum - minimum)));
        return true;
    });
    return percent >= 0 ? std::optional<int>(percent) : std::nullopt;
}
bool DdcWrite(const std::wstring& device, int percent) {
    return WithPhysical(device, [&](HANDLE handle) {
        DWORD minimum = 0, current = 0, maximum = 0;
        if (!GetMonitorBrightness(handle, &minimum, &current, &maximum) || maximum <= minimum) return false;
        return SetMonitorBrightness(handle, minimum + static_cast<DWORD>(std::lround((maximum - minimum) * percent / 100.0))) != FALSE;
    });
}
// WMI: laptop and tablet panels.
com_ptr<IWbemServices> Wmi() {
    com_ptr<IWbemLocator> locator;
    com_ptr<IWbemServices> services;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(locator.put())))) return nullptr;
    BSTR space = SysAllocString(L"ROOT\\WMI");
    const HRESULT connected = locator->ConnectServer(space, nullptr, nullptr, nullptr, 0, nullptr, nullptr, services.put());
    SysFreeString(space);
    if (FAILED(connected)) return nullptr;
    CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                      RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return services;
}
std::optional<int> WmiRead() {
    const auto services = Wmi();
    if (!services) return std::nullopt;
    com_ptr<IEnumWbemClassObject> rows;
    BSTR language = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    const HRESULT hr = services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put());
    SysFreeString(language);
    SysFreeString(query);
    if (FAILED(hr) || !rows) return std::nullopt;
    com_ptr<IWbemClassObject> row;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned) return std::nullopt;
    VARIANT value;
    VariantInit(&value);
    std::optional<int> out;
    if (SUCCEEDED(row->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)) && (value.vt == VT_UI1 || value.vt == VT_I4))
        out = value.vt == VT_UI1 ? value.bVal : value.lVal;
    VariantClear(&value);
    return out;
}
bool WmiWrite(int percent) {
    const auto services = Wmi();
    if (!services) return false;
    com_ptr<IEnumWbemClassObject> rows;
    BSTR language = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    const HRESULT hr = services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put());
    SysFreeString(language);
    SysFreeString(query);
    if (FAILED(hr) || !rows) return false;
    com_ptr<IWbemClassObject> row, type, signature, input;
    ULONG returned = 0;
    if (FAILED(rows->Next(2000, 1, row.put(), &returned)) || !returned) return false;
    VARIANT path;
    VariantInit(&path);
    if (FAILED(row->Get(L"__PATH", 0, &path, nullptr, nullptr)) || path.vt != VT_BSTR) return false;
    BSTR className = SysAllocString(L"WmiMonitorBrightnessMethods"), method = SysAllocString(L"WmiSetBrightness");
    bool ok = SUCCEEDED(services->GetObject(className, 0, nullptr, type.put(), nullptr)) &&
              SUCCEEDED(type->GetMethod(method, 0, signature.put(), nullptr)) && SUCCEEDED(signature->SpawnInstance(0, input.put()));
    if (ok) {
        VARIANT timeout, level;
        VariantInit(&timeout);
        VariantInit(&level);
        timeout.vt = VT_I4;timeout.lVal = 0;
        level.vt = VT_UI1;level.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
        ok = SUCCEEDED(input->Put(L"Timeout", 0, &timeout, 0)) && SUCCEEDED(input->Put(L"Brightness", 0, &level, 0)) &&
             SUCCEEDED(services->ExecMethod(path.bstrVal, method, 0, nullptr, input.get(), nullptr, nullptr));
    }
    SysFreeString(className);
    SysFreeString(method);
    VariantClear(&path);
    return ok;
}
// How each adjustable display is driven; refreshed with readBrightness.
struct Adjustable { std::wstring device, name; bool wmi = false; int level = 0; };
std::vector<Adjustable> adjustable;
void ReadBrightness() {
    adjustable.clear();
    bool wmiUsed = false;
    for (const auto& display : ActiveDisplays()) {
        if (display.internal && !wmiUsed) {
            if (const auto level = WmiRead()) {
                adjustable.push_back({display.device, display.name, true, *level});
                wmiUsed = true;
                continue;
            }
        }
        if (const auto level = DdcRead(display.device)) adjustable.push_back({display.device, display.name, false, *level});
    }
}

// --- notification area -----------------------------------------------------
struct ChevronText {
    BSTR value = nullptr;
    ~ChevronText() { SysFreeString(value); }
    std::wstring_view View() const {
        return value ? std::wstring_view(value, SysStringLen(value)) : std::wstring_view{};
    }
};
com_ptr<IUIAutomationInvokePattern> Win11Chevron(HWND tray) {
    const DWORD owner = TrayWindowProcess(tray);
    if (!owner) return nullptr;
    const auto deadline = GetTickCount64() + 700;
    com_ptr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(automation.put()))) &&
        FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(automation.put())))) return nullptr;
    if (const auto limits = automation.try_as<IUIAutomation2>()) {
        limits->put_ConnectionTimeout(250);
        limits->put_TransactionTimeout(350);
    }
    // On a hidden taskbar only the XAML bridge may expose the controls. The
    // root can duplicate those peers, so consult it only if all bridges miss.
    std::vector<HWND> hosts;
    for (HWND bridge = nullptr; (bridge = FindWindowExW(tray, bridge,
             L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr));) {
        if (hosts.size() >= 4 || GetTickCount64() >= deadline) return nullptr;
        if (TrayWindowProcess(bridge) == owner) hosts.push_back(bridge);
    }
    hosts.push_back(tray);
    VARIANT name{};
    name.vt = VT_BSTR;
    name.bstrVal = SysAllocString(L"SystemTray.NormalButton");
    if (!name.bstrVal) return nullptr;
    com_ptr<IUIAutomationCondition> byClass, image;
    automation->CreatePropertyCondition(UIA_ClassNamePropertyId, name, byClass.put());
    VariantClear(&name);
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ImageControlTypeId;
    automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, image.put());
    com_ptr<IUIAutomationCacheRequest> cache;
    if (!byClass || !image || FAILED(automation->CreateCacheRequest(cache.put())) || !cache) return nullptr;
    for (const auto property : {UIA_BoundingRectanglePropertyId, UIA_AutomationIdPropertyId,
             UIA_ProcessIdPropertyId, UIA_ControlTypePropertyId, UIA_IsEnabledPropertyId})
        if (FAILED(cache->AddProperty(property))) return nullptr;

    std::vector<TrayChevronCandidate> candidates;
    std::vector<com_ptr<IUIAutomationElement>> peers;
    unsigned inspected = 0;
    for (const HWND host : hosts) {
        if (host == tray && !candidates.empty()) break;
        if (GetTickCount64() >= deadline || TrayWindowProcess(host) != owner) return nullptr;
        com_ptr<IUIAutomationElement> root;
        com_ptr<IUIAutomationElementArray> buttons;
        int count = 0;
        if (FAILED(automation->ElementFromHandle(host, root.put())) || !root || GetTickCount64() >= deadline ||
            FAILED(root->FindAllBuildCache(TreeScope_Descendants, byClass.get(), cache.get(), buttons.put())) ||
            !buttons || FAILED(buttons->get_Length(&count))) continue;
        if (count < 0 || count > 128) return nullptr;
        for (int i = 0; i < count; ++i) {
            if (GetTickCount64() >= deadline) return nullptr;
            com_ptr<IUIAutomationElement> button;
            RECT bounds{};
            int pid = 0;
            CONTROLTYPEID control = 0;
            BOOL enabled = FALSE;
            ChevronText id;
            if (FAILED(buttons->GetElement(i, button.put())) || !button ||
                FAILED(button->get_CachedProcessId(&pid)) || static_cast<DWORD>(pid) != owner ||
                FAILED(button->get_CachedControlType(&control)) || control != UIA_ButtonControlTypeId ||
                FAILED(button->get_CachedBoundingRectangle(&bounds)) || IsRectEmpty(&bounds) ||
                FAILED(button->get_CachedAutomationId(&id.value)) || FAILED(button->get_CachedIsEnabled(&enabled))) continue;
            TrayChevronCandidate entry{static_cast<int>(bounds.left), static_cast<int>(bounds.right),
                std::wstring(id.View()), false, enabled != FALSE, false};
            if (IsSpecificTrayChevronId(id.View()) || IsGenericTrayButtonId(id.View())) {
                if (++inspected > 12 || GetTickCount64() >= deadline) return nullptr;
                com_ptr<IUIAutomationElement> child;
                if (FAILED(button->FindFirst(TreeScope_Descendants, image.get(), child.put()))) return nullptr;
                entry.hasImage = static_cast<bool>(child);
                if (!entry.hasImage) {
                    ChevronText label;
                    if (GetTickCount64() >= deadline || FAILED(button->get_CurrentName(&label.value))) return nullptr;
                    entry.namedChevron = IsTrayChevronName(label.View());
                }
            } else if (id.View() != L"NotifyItemIcon") continue;
            candidates.push_back(std::move(entry));
            peers.push_back(std::move(button));
        }
    }
    const bool rtl = (GetWindowLongPtrW(tray, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) != 0;
    const int chosen = ChooseTrayChevron(candidates, rtl);
    if (chosen < 0 || GetTickCount64() >= deadline || TrayWindowProcess(tray) != owner) return nullptr;
    com_ptr<IUIAutomationInvokePattern> invoke;
    if (FAILED(peers[chosen]->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(invoke.put()))) ||
        GetTickCount64() >= deadline || TrayWindowProcess(tray) != owner) return nullptr;
    return invoke;
}
bool VisibleTrayWindow(HWND window) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)) return false;
    DWORD cloaked=0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return false;
    if (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_LAYERED) {
        COLORREF key=0;BYTE alpha=255;DWORD flags=0;
        if (GetLayeredWindowAttributes(window,&key,&alpha,&flags) && (flags&LWA_ALPHA) && !alpha) return false;
    }
    RECT bounds{},intersection{};MONITORINFO monitor{sizeof(monitor)};
    return GetWindowRect(window,&bounds) && GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor) &&
        IntersectRect(&intersection,&bounds,&monitor.rcMonitor) &&
        intersection.right-intersection.left>8 && intersection.bottom-intersection.top>8;
}
struct ExplorerTray {
    HWND bar = nullptr;
    DWORD pid = 0;
    bool Current() const {
        return pid && TrayWindowProcess(bar) == pid && TrayWindowProcess(GetShellWindow()) == pid;
    }
    HWND Panel() const {
        if (!Current()) return nullptr;
        // Multiple taskbar implementations and stale flyouts may coexist.
        for (const auto* cls : {L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
            HWND panel = nullptr;
            while ((panel = FindWindowExW(nullptr, panel, cls, nullptr))) {
                if (TrayWindowProcess(panel) == pid && VisibleTrayWindow(panel)) return panel;
            }
        }
        return nullptr;
    }
};
ExplorerTray FindExplorerTray() {
    const auto pid = TrayWindowProcess(GetShellWindow());
    if (!pid) return {};
    HWND bar = nullptr;
    while ((bar = FindWindowExW(nullptr, bar, L"Shell_TrayWnd", nullptr))) {
        if (TrayWindowProcess(bar) == pid) return {bar, pid};
    }
    return {};
}
// The chevron toggles the panel. After resolving a potentially slow UIA
// provider, recheck both Explorer and the expected state immediately before
// invoking. Never retry an ambiguous click (a late response would toggle twice).
bool ToggleOverflow(const ExplorerTray& tray, HWND expected, const std::function<bool()>& cancelled) {
    const auto ready = [&] {
        return !(cancelled && cancelled()) && tray.Current() && tray.Panel() == expected;
    };
    if (const HWND button = Win10Chevron(tray.bar)) {
        return ready() && TrayWindowProcess(button) == tray.pid && SendMessageTimeoutW(button, BM_CLICK, 0, 0,
            SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 400, nullptr);
    }
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) return false;
    struct Apartment {
        bool initialized;
        ~Apartment() { if (initialized) CoUninitialize(); }
    } scope{SUCCEEDED(apartment)};
    const auto invoke = Win11Chevron(tray.bar);
    return invoke && ready() && SUCCEEDED(invoke->Invoke());
}

// When Explorer's XAML tray overflow sits near the top of a monitor (e.g.
// below the top menu bar), WinUI clamps multi-line tooltips down onto the top
// row of tray icons and swallows pointer input. While the overflow panel is
// visible, mark its non-interactive tooltip popups click-through
// (WS_EX_LAYERED | WS_EX_TRANSPARENT) without moving the HWND (moving a WinUI
// Xaml_WindowedPopupClass causes XAML to snap it back in a layout loop).
void MakeTrayOverflowTooltipsClickThrough(HWND panel, DWORD pid, HWND trayBar) {
    if (!panel || !pid || TrayWindowProcess(panel) != pid || !VisibleTrayWindow(panel)) return;
    struct Context {
        HWND panel, trayBar;
        DWORD pid;
    } ctx{panel, trayBar, pid};
    EnumWindows([](HWND candidate, LPARAM data) -> BOOL {
        const auto& c = *reinterpret_cast<const Context*>(data);
        if (candidate == c.panel || !IsWindowVisible(candidate) || TrayWindowProcess(candidate) != c.pid) return TRUE;
        wchar_t cls[64]{};
        const int length = GetClassNameW(candidate, cls, 64);
        if (length <= 0) return TRUE;
        const std::wstring_view className(cls, static_cast<std::size_t>(length));
        const LONG_PTR exStyle = GetWindowLongPtrW(candidate, GWL_EXSTYLE);
        if (!IsTrayOverflowTooltipStyle(exStyle, className)) return TRUE;
        const HWND owner = GetWindow(candidate, GW_OWNER);
        if (className == L"Xaml_WindowedPopupClass") {
            if (owner != c.panel) return TRUE;
        } else if (owner && owner != c.panel && owner != c.trayBar) {
            return TRUE;
        }
        const LONG_PTR desired = ClickThroughTooltipExStyle(exStyle);
        if (exStyle != desired) {
            SetWindowLongPtrW(candidate, GWL_EXSTYLE, desired);
            if ((exStyle & WS_EX_LAYERED) == 0 && (exStyle & WS_EX_NOREDIRECTIONBITMAP) == 0) {
                SetLayeredWindowAttributes(candidate, 0, 255, LWA_ALPHA);
            }
            SetWindowPos(candidate, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

struct TrayTooltipGuardState {
    std::mutex mutex;
    HWND panel = nullptr;
    HWND trayBar = nullptr;
    DWORD pid = 0;
    std::uint64_t generation = 0;
    bool running = false;
};
TrayTooltipGuardState& TrayTooltipGuard() {
    static auto* state = new TrayTooltipGuardState();
    return *state;
}
thread_local struct {
    HWND panel = nullptr;
    HWND trayBar = nullptr;
    DWORD pid = 0;
} g_guardThread;

void CALLBACK TrayTooltipWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) {
    if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (event == EVENT_OBJECT_HIDE && hwnd == g_guardThread.panel) {
        PostQuitMessage(0);
        return;
    }
    if (g_guardThread.panel) {
        MakeTrayOverflowTooltipsClickThrough(g_guardThread.panel, g_guardThread.pid, g_guardThread.trayBar);
    }
}

void StartTrayTooltipGuard(HWND panel, DWORD pid, HWND trayBar) {
    if (!panel || !pid || !VisibleTrayWindow(panel)) return;
    MakeTrayOverflowTooltipsClickThrough(panel, pid, trayBar);
    auto& state = TrayTooltipGuard();
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.panel = panel;
        state.trayBar = trayBar;
        state.pid = pid;
        ++state.generation;
        if (state.running) return;
        state.running = true;
    }
    try {
        std::thread([] {
            for (;;) {
                HWND panel = nullptr, trayBar = nullptr;
                DWORD pid = 0;
                std::uint64_t myGen = 0;
                {
                    auto& state = TrayTooltipGuard();
                    std::lock_guard<std::mutex> lock(state.mutex);
                    panel = state.panel;
                    trayBar = state.trayBar;
                    pid = state.pid;
                    myGen = state.generation;
                    if (!VisibleTrayWindow(panel)) {
                        state.running = false;
                        return;
                    }
                }
                g_guardThread = {panel, trayBar, pid};
                DWORD actualPid = 0;
                const DWORD tid = panel ? GetWindowThreadProcessId(panel, &actualPid) : 0;
                HWINEVENTHOOK visHook = nullptr;
                if (tid && actualPid == pid) {
                    visHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr,
                        TrayTooltipWinEvent, pid, tid, WINEVENT_OUTOFCONTEXT);
                }
                const UINT_PTR timer = SetTimer(nullptr, 0, 50, nullptr);
                MakeTrayOverflowTooltipsClickThrough(panel, pid, trayBar);
                MSG message{};
                while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                    if (message.message == WM_TIMER && message.wParam == timer) {
                        std::uint64_t currentGen = 0;
                        {
                            auto& state = TrayTooltipGuard();
                            std::lock_guard<std::mutex> lock(state.mutex);
                            currentGen = state.generation;
                            g_guardThread.panel = state.panel;
                            g_guardThread.trayBar = state.trayBar;
                            g_guardThread.pid = state.pid;
                        }
                        if (currentGen != myGen || !VisibleTrayWindow(g_guardThread.panel)) {
                            PostQuitMessage(0);
                        } else {
                            MakeTrayOverflowTooltipsClickThrough(g_guardThread.panel,
                                g_guardThread.pid, g_guardThread.trayBar);
                        }
                    }
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (timer) KillTimer(nullptr, timer);
                if (visHook) UnhookWinEvent(visHook);
                g_guardThread = {};
                auto& state = TrayTooltipGuard();
                std::lock_guard<std::mutex> lock(state.mutex);
                if (state.generation == myGen || !VisibleTrayWindow(state.panel)) {
                    state.running = false;
                    return;
                }
            }
        }).detach();
    } catch (...) {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.running = false;
    }
}
}  // namespace

State Read(const std::wstring& display, bool readBrightness) {
    State state;
    const auto radios = AllRadios();
    for (const auto& radio : radios) {
        try {
            const auto kind = radio.Kind();
            const bool on = radio.State() == Radios::RadioState::On;
            if (kind == Radios::RadioKind::WiFi && !state.wifi.available) state.wifi = {true, on};
            if (kind == Radios::RadioKind::Bluetooth && !state.bluetooth.available) state.bluetooth = {true, on};
            if (Wireless(kind)) {
                state.airplaneAvailable = true;
                if (on) state.airplaneOn = false;
            }
        } catch (...) {}
    }
    // Airplane is on only when every wireless radio is off.
    if (state.airplaneAvailable) {
        state.airplaneOn = true;
        for (const auto& radio : radios) {
            try {
                if (Wireless(radio.Kind()) && radio.State() == Radios::RadioState::On) state.airplaneOn = false;
            } catch (...) {}
        }
    }
    ReadAdapters(state);
    if (state.wifi.on || (!state.wifi.available && state.wifiAdapter.value_or(false))) ReadWifi(state);
    if (const auto manager = Tethering(state.hotspotReason)) {
        state.hotspotAvailable = true;
        try { state.hotspotOn = manager->TetheringOperationalState() == Operators::TetheringOperationalState::On; } catch (...) {}
    }
    ReadAudio(state);
    if (readBrightness) ReadBrightness();
    for (const auto& item : adjustable) state.displays.push_back({item.device, item.name});
    if (!adjustable.empty()) {
        const auto found = std::find_if(adjustable.begin(), adjustable.end(), [&](const auto& a) { return a.device == display; });
        const auto& chosen = found != adjustable.end() ? *found : adjustable.front();
        state.brightnessAvailable = true;
        state.display = chosen.device;
        state.brightness = chosen.level;
    }
    state.battery = ReadBattery();
    // Checked on every read and cheaply: the taskbar exists. Finding the
    // overflow button (UI Automation, slow, and not ready while Explorer
    // starts) waits for the click, so the row never appears late.
    return state;
}

bool SetRadio(bool wifi, bool on) {
    bool ok = false;
    for (auto& radio : AllRadios()) {
        try {
            if (radio.Kind() == (wifi ? Radios::RadioKind::WiFi : Radios::RadioKind::Bluetooth))
                ok = SetState(radio, on) || ok;
        } catch (...) {}
    }
    if (on) airplaneRestore.clear();
    return ok;
}
bool SetAirplane(bool on) {
    bool ok = false;
    auto radios = AllRadios();
    if (on) {
        airplaneRestore.clear();
        for (auto& radio : radios) {
            try {
                if (!Wireless(radio.Kind())) continue;
                try {
                    if (radio.State() == Radios::RadioState::On) airplaneRestore.insert(std::wstring(radio.Name()));
                } catch (...) {}
                ok = SetState(radio, false) || ok;
            } catch (...) {}
        }
    } else {
        // Restore what airplane mode switched off, or everything when unknown.
        for (auto& radio : radios) {
            try {
                if (!Wireless(radio.Kind())) continue;
                bool restore = airplaneRestore.empty();
                if (!restore) {
                    try { restore = airplaneRestore.count(std::wstring(radio.Name())) != 0; }
                    catch (...) { restore = true; }
                }
                if (restore) ok = SetState(radio, true) || ok;
            } catch (...) {}
        }
        airplaneRestore.clear();
    }
    return ok;
}
bool SetHotspot(bool on) {
    std::wstring reason;
    const auto manager = Tethering(reason);
    if (!manager) return false;
    try {
        auto operation = on ? manager->StartTetheringAsync() : manager->StopTetheringAsync();
        if (!CompleteWithin(operation, std::chrono::seconds(3))) return false;
        const auto result = operation.GetResults();
        return result.Status() == Operators::TetheringOperationStatus::Success;
    } catch (...) { return false; }
}
bool SetVolume(int percent) {
    const auto endpoint = Endpoint();
    return endpoint && SUCCEEDED(endpoint->SetMasterVolumeLevelScalar(std::clamp(percent, 0, 100) / 100.f, nullptr)) &&
           (percent == 0 || SUCCEEDED(endpoint->SetMute(FALSE, nullptr)));
}
bool SetMute(bool muted) {
    const auto endpoint = Endpoint();
    return endpoint && SUCCEEDED(endpoint->SetMute(muted, nullptr));
}
bool SetOutput(const std::wstring& id) {
    State known;
    ReadAudio(known);
    if (std::none_of(known.outputs.begin(), known.outputs.end(), [&](const auto& o) { return o.id == id; })) return false;
    com_ptr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(PolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig), policy.put_void())) || !policy)
        return false;
    bool ok = true;
    for (const auto role : {eConsole, eMultimedia, eCommunications}) ok = SUCCEEDED(policy->SetDefaultEndpoint(id.c_str(), role)) && ok;
    return ok;
}
bool SetBrightness(const std::wstring& display, int percent) {
    percent = std::clamp(percent, 0, 100);
    for (auto& item : adjustable)
        if (item.device == display) {
            const bool ok = item.wmi ? WmiWrite(percent) : DdcWrite(display, percent);
            if (ok) item.level = percent;
            return ok;
        }
    return false;
}
HWND VisibleTrayOverflow() { return FindExplorerTray().Panel(); }

bool CloseTrayOverflow(HWND expected) {
    const auto tray = FindExplorerTray();
    if (!expected || tray.Panel() != expected) return false;
    // Use Explorer's own toggle. Never destroy its window, force-hide it,
    // or send a global Escape that could dismiss an unrelated app's menu.
    const bool invoked = ToggleOverflow(tray, expected, {});
    const auto deadline = GetTickCount64() + 450;
    while (invoked && tray.Panel() == expected && GetTickCount64() < deadline) Sleep(12);
    return tray.Panel() != expected;
}

bool OpenTrayOverflow(POINT anchor, TrayPlacement placement, const std::function<bool()>& cancelled) {
    const auto started = GetTickCount64();
    const auto finish = [started](bool ok, const char* stage) {
        diag::Log("control-center-tray", std::string(stage) + (ok ? " success" : " failed") +
            " elapsed-ms=" + std::to_string(GetTickCount64() - started));
        return ok;
    };
    const auto monitor = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    const auto tray = FindExplorerTray();
    if (!tray.Current() || !monitor) return finish(false, "shell-unavailable");
    const auto aborted = [&] { return cancelled && cancelled(); };
    if (aborted()) return false;
    const HWND previous = GetForegroundWindow();
    HWND panel = tray.Panel();
    const bool invoked = !panel && ToggleOverflow(tray, nullptr, cancelled);
    if (!panel) {
        const auto deadline = GetTickCount64() + 1200;
        // Once invoked, observe even a cancelled request so a late popup can
        // be dismissed. Do not toggle twice after an uncertain Shell response.
        do {
            panel = tray.Panel();
            if (panel || !invoked || !tray.Current()) break;
            Sleep(12);
        } while (GetTickCount64() < deadline);
        if (!panel) return finish(false, invoked ? "tray-open-unconfirmed" : "overflow-button-unavailable");
    }
    const auto cancel = [&] {
        if (invoked && tray.Panel() == panel) CloseTrayOverflow(panel);
        return finish(false, "cancelled");
    };
    // Some shell versions enforce their own position. Keep a still-visible
    // popup tracked by the Dock so the next press can close it normally.
    const auto nativePosition = [&] {
        if (aborted()) return cancel();
        const bool visible = tray.Panel() == panel;
        if (visible) StartTrayTooltipGuard(panel, tray.pid, tray.bar);
        return finish(visible, "overflow-native-position");
    };
    // The first size can belong to the primary monitor. Correct the position
    // after Explorer has handled the destination DPI and finished animating.
    const auto deadline = GetTickCount64() + 320;
    unsigned stable = 0, moves = 0;
    for (;;) {
        if (aborted()) return cancel();
        MONITORINFO info{sizeof(info)};
        RECT rect{};
        if (tray.Panel() != panel) return finish(false, "overflow-dismissed");
        if (!GetMonitorInfoW(monitor, &info) || !GetWindowRect(panel, &rect) || IsRectEmpty(&rect))
            return nativePosition();
        const auto work = IsRectEmpty(&info.rcWork) ? info.rcMonitor : info.rcWork;
        const auto p = TrayOrigin(anchor, placement, work, rect.right - rect.left, rect.bottom - rect.top);
        const bool atTarget = MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) == monitor &&
            std::abs(rect.left - p.x) <= 2 && std::abs(rect.top - p.y) <= 2;
        if (atTarget) {
            if (++stable >= 3) break;
        } else {
            stable = 0;
            if (moves < 4) {
                if (!SetWindowPos(panel, nullptr, p.x, p.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER |
                        SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS)) return nativePosition();
                ++moves;
            }
        }
        if (GetTickCount64() >= deadline) return nativePosition();
        Sleep(20);
    }
    if (aborted()) return cancel();
    if (tray.Panel() != panel) return finish(false, "overflow-dismissed");
    // Do not take focus back from an icon's own menu or another app that
    // the user switched to while Explorer was loading.
    const auto foreground = GetForegroundWindow();
    if (invoked && foreground != panel && (foreground == previous || foreground == tray.bar))
        SetForegroundWindow(panel);
    StartTrayTooltipGuard(panel, tray.pid, tray.bar);
    return finish(true, "overflow-visible");
}
}  // namespace lume::platform::windows::control_center
