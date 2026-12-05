#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <oleidl.h>
#include <functional>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {
inline constexpr std::size_t IslandClipboardLimit=20;
inline constexpr std::size_t IslandClipboardMaxLimit=1000;
inline constexpr std::size_t IslandTextLimit=65536;
struct IslandClip {
    std::uint64_t id=0;
    enum class Kind { Text, Files, Image };
    Kind kind=Kind::Text;
    std::wstring text;
    std::vector<std::wstring> files;
    DWORD effect=DROPEFFECT_COPY;
    enum class ImageType { Dib, DibV5, Png };
    ImageType imageType=ImageType::Dib;
    std::vector<unsigned char> image;
    // History entries of a persistent store keep the full image in an
    // encrypted file: only its identity stays here and loadImage reads it back.
    std::size_t imageBytes=0;
    std::uint64_t imageHash=0;
    std::function<std::vector<unsigned char>()> loadImage;
    std::vector<unsigned char> ImageData() const;
    unsigned imageWidth=0,imageHeight=0;
    std::shared_ptr<const WidgetBitmap> thumbnail;
    bool Same(const IslandClip&) const;
};
enum class IslandClipboardRead { Ready, Busy, Excluded, Unsupported };
IslandClipboardRead ReadIslandClipboard(HWND,IslandClip&);
bool WriteIslandClipboard(HWND,const IslandClip&);
std::wstring IslandClipLabel(const IslandClip&,bool english);

// Shared by all monitor windows. Only UI-thread methods mutate the model;
// encrypted, atomic persistence writes immutable snapshots off the UI thread.
class IslandToolsData final {
public:
    explicit IslandToolsData(std::filesystem::path file={});
    ~IslandToolsData();
    std::deque<std::shared_ptr<const IslandClip>> history;
    std::vector<std::wstring> files;
    // Optional host port; production uses the disposable Shell helper.
    std::function<void(const std::wstring&)> openFile;
    // UI-thread observer; disk workers only persist immutable snapshots.
    std::function<void()> onChanged;
    DWORD selfCopySequence=0;
    bool clipboardEnabled=true,stashEnabled=true;
    std::size_t clipboardLimit=IslandClipboardLimit;
    void ApplyPreferences(bool clipboard,bool stash,std::size_t limit);
    bool Remember(IslandClip);
    std::shared_ptr<const IslandClip> FindClip(std::uint64_t id) const;
    bool RemoveClip(std::uint64_t id);
    void Changed();
    void Flush();
private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
    std::uint64_t nextClipId_=1;
    std::uint64_t AllocateClipId();
    bool TrimHistory();
    void Changed(IslandClip* image);
};
}
