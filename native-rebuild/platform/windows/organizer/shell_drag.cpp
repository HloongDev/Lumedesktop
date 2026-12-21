#include "platform/windows/organizer/shell_drag.h"
#include "platform/windows/lume_window_ids.h"
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <cwchar>

namespace lume::platform::windows {
bool OverDesktop(POINT screen) {
    const HWND root = GetAncestor(WindowFromPoint(screen), GA_ROOT);
    wchar_t name[32]{};
    if (!root || !GetClassNameW(root, name, 32) || (wcscmp(name, L"Progman") && wcscmp(name, L"WorkerW"))) return false;
    DWORD shell = 0, owner = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    GetWindowThreadProcessId(root, &owner);
    return shell && shell == owner;
}
bool OverOrganizer(POINT screen) {
    const HWND root = GetAncestor(WindowFromPoint(screen), GA_ROOT);
    return root && GetPropW(root, lume::window_ids::DesktopShelfProp) != nullptr;
}
bool OverProgram(POINT screen) {
    const HWND root = GetAncestor(WindowFromPoint(screen), GA_ROOT);
    if (!root || OverDesktop(screen)) return false;
    DWORD owner = 0;
    GetWindowThreadProcessId(root, &owner);
    if (owner == GetCurrentProcessId())
        return GetPropW(root, lume::window_ids::DesktopShelfProp) != nullptr ||
               GetPropW(root, lume::window_ids::FileDropProp) != nullptr;
    wchar_t name[32]{};
    return !(GetClassNameW(root, name, 32) &&
             (!wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd")));
}
namespace {
bool PointerOverDesktop() {
    POINT cursor{};
    return GetCursorPos(&cursor) && OverDesktop(cursor);
}
// The default drop source, except that a release over the desktop cancels.
class DesktopDropSource final : public IDropSource {
public:
    bool desktop = false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IDropSource) { *out = static_cast<IDropSource*>(this); AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override { return --references_; }  // stack owned
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        if (keys & MK_LBUTTON) return S_OK;
        if (PointerOverDesktop()) { desktop = true; return DRAGDROP_S_CANCEL; }
        return DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        // Over the desktop a release does not copy, so show no copy cursor.
        if (!PointerOverDesktop()) return DRAGDROP_S_USEDEFAULTCURSORS;
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return S_OK;
    }
private:
    ULONG references_ = 1;
};
// Fallback CF_HDROP IDataObject for cross-directory multi-selections (e.g.
// User Desktop + Public Desktop folders/files) where SHCreateShellItemArray's
// BHID_DataObject can fail or omit CF_HDROP.
class FileDropDataObject final : public IDataObject {
public:
    explicit FileDropDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDataObject) return E_NOINTERFACE;
        *out = static_cast<IDataObject*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* fmt) override {
        return fmt && fmt->cfFormat == CF_HDROP && fmt->dwAspect == DVASPECT_CONTENT &&
               fmt->lindex == -1 && (fmt->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* fmt, STGMEDIUM* medium) override {
        if (!medium) return E_POINTER;
        *medium = {};
        if (QueryGetData(fmt) != S_OK) return DV_E_FORMATETC;
        std::size_t chars = 1;
        for (const auto& p : paths_) chars += p.size() + 1;
        const std::size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!mem) return E_OUTOFMEMORY;
        auto* raw = static_cast<unsigned char*>(GlobalLock(mem));
        if (!raw) { GlobalFree(mem); return E_OUTOFMEMORY; }
        DROPFILES header{};
        header.pFiles = sizeof(DROPFILES);
        header.fWide = TRUE;
        std::memcpy(raw, &header, sizeof(header));
        auto* dst = reinterpret_cast<wchar_t*>(raw + sizeof(DROPFILES));
        for (const auto& p : paths_) {
            std::memcpy(dst, p.data(), p.size() * sizeof(wchar_t));
            dst += p.size() + 1;
        }
        GlobalUnlock(mem);
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = mem;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return SHCreateStdEnumFmtEtc(1, &fmt, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
private:
    ~FileDropDataObject() = default;
    std::atomic<ULONG> refs_{1};
    std::vector<std::wstring> paths_;
};

DragOutResult Drag(HWND source, const std::vector<std::wstring>& paths, bool desktopTakesBack,DWORD allowed=DROPEFFECT_COPY|DROPEFFECT_LINK) {
    using Microsoft::WRL::ComPtr;
    if (paths.empty()) return {};
    const HRESULT ole = OleInitialize(nullptr);
    if (FAILED(ole) && ole != RPC_E_CHANGED_MODE) return {};
    struct Ole { HRESULT result; ~Ole() { if (SUCCEEDED(result)) OleUninitialize(); } } oleLease{ole};
    std::vector<PIDLIST_ABSOLUTE> items;
    std::vector<std::wstring> existingPaths;
    struct Items {
        std::vector<PIDLIST_ABSOLUTE>& value;
        ~Items() { for (auto item : value) CoTaskMemFree(item); }
    } itemsLease{items};
    for (const auto& path : paths) {
        if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        existingPaths.push_back(path);
        PIDLIST_ABSOLUTE item = nullptr;
        if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)) && item) items.push_back(item);
    }
    if (existingPaths.empty()) return {};
    ComPtr<IShellItemArray> array;
    ComPtr<IDataObject> data;
    if (!items.empty() &&
        SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(items.size()),
            const_cast<PCIDLIST_ABSOLUTE_ARRAY>(items.data()), &array)) && array) {
        array->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    }
    if (data) {
        FORMATETC hdropFmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (data->QueryGetData(&hdropFmt) != S_OK) data.Reset();
    }
    if (!data) data.Attach(new FileDropDataObject(std::move(existingPaths)));
    ComPtr<IDragSourceHelper> imageHelper;
    if (desktopTakesBack && source &&
        SUCCEEDED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&imageHelper)))) {
        // Ask the organizer for its transparent icon before SHDoDragDrop can
        // substitute the Shell's generic thumbnail from the file data object.
        imageHelper->InitializeFromWindow(source, nullptr, data.Get());
    }
    DesktopDropSource desktopSource;
    DragOutResult result;
    // A null drop source uses the shell's own, which also shows the drag image.
    const HRESULT dropped = SHDoDragDrop(source, data.Get(), desktopTakesBack ? &desktopSource : nullptr,
                                         allowed, &result.effect);
    result.desktop = desktopSource.desktop;
    if (dropped != DRAGDROP_S_DROP) result.effect = DROPEFFECT_NONE;
    POINT cursor{};
    result.organizer = result.effect != DROPEFFECT_NONE && GetCursorPos(&cursor) && OverOrganizer(cursor);
    return result;
}
}
DWORD DragPathsOut(HWND source, const std::vector<std::wstring>& paths) {
    return Drag(source, paths, false).effect;
}
DWORD DragPathsOutWithEffect(HWND source,const std::vector<std::wstring>& paths,DWORD allowed){
    return Drag(source,paths,false,allowed&(DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK)).effect;
}
DragOutResult DragPathsOutToDesktop(HWND source, const std::vector<std::wstring>& paths) {
    return Drag(source, paths, true);
}
}
