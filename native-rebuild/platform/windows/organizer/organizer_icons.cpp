#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

namespace lume::platform::windows {
namespace {
std::atomic_uint workers{0};
constexpr std::uint32_t DiskCacheMagic = 0x4C494343u; // "CCIL"
constexpr std::uint32_t DiskCacheVersion = 1u;
constexpr std::size_t DiskCacheMaxBytes = 24u * 1024u * 1024u;
struct FileStamp {
    bool valid = false;
    std::uint64_t size = 0;
    std::uint64_t mtime = 0;
};
bool Local(const std::wstring& path){
    return path.size()>=3&&path.size()<=32767&&
        ((path[0]>=L'A'&&path[0]<=L'Z')||(path[0]>=L'a'&&path[0]<=L'z'))&&
        path[1]==L':'&&(path[2]==L'\\'||path[2]==L'/')&&path.find(L'\0')==std::wstring::npos;
}
FileStamp ReadFileStamp(const std::wstring& path) {
    if (!Local(path)) return {IsDockShellTarget(path), 0, 0};
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return {};
    FileStamp stamp;
    stamp.valid = true;
    stamp.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    stamp.mtime = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return stamp;
}
bool ValidPremultiplied(const WidgetBitmap& bitmap) {
    if (!bitmap.width || !bitmap.height || bitmap.width > 256 || bitmap.height > 256 ||
        bitmap.pixels.size() != static_cast<std::size_t>(bitmap.width) * bitmap.height) return false;
    for (const auto color : bitmap.pixels) {
        const auto alpha = color >> 24;
        if (((color >> 16) & 255) > alpha || ((color >> 8) & 255) > alpha || (color & 255) > alpha) return false;
    }
    return true;
}
}
unsigned OrganizerIconPixelsForDpi(unsigned dpi){
    // Grid icons are 44 DIP (list/collapsed icons are smaller). Keep the
    // original 64px floor and request real pixels for higher-DPI displays.
    return static_cast<unsigned>(std::clamp<std::uint64_t>(
        (static_cast<std::uint64_t>(dpi)*44+95)/96,64,256));
}
struct OrganizerIconCache::Impl {
    struct CachedIcon {
        std::shared_ptr<const WidgetBitmap> pixels;
        unsigned requestedSize=0;
        ULONGLONG retryAfter=0;
        std::uint64_t used=0;
        std::uint64_t fileSize=0;
        std::uint64_t fileMtime=0;
    };
    struct DiskRecord {
        std::wstring path;
        unsigned pixelSize = 0;
        std::uint64_t fileSize = 0;
        std::uint64_t fileMtime = 0;
        std::shared_ptr<const WidgetBitmap> pixels;
    };
    Impl(Loader loader,bool keepRecent,std::size_t maxWanted)
        : loader(std::move(loader)),keepRecent(keepRecent),maxWanted(maxWanted){}
    ~Impl(){Stop();}
    void ConfigureDiskCache(std::filesystem::path file) {
        std::map<std::wstring, CachedIcon> loaded;
        if (!file.empty()) {
            HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER size{};
                std::vector<unsigned char> raw;
                if (GetFileSizeEx(handle, &size) && size.QuadPart >= 12 &&
                    static_cast<std::uint64_t>(size.QuadPart) <= DiskCacheMaxBytes) {
                    raw.resize(static_cast<std::size_t>(size.QuadPart));
                    DWORD read = 0;
                    if (!ReadFile(handle, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr) ||
                        read != raw.size()) raw.clear();
                }
                CloseHandle(handle);
                std::size_t pos = 0;
                const auto take = [&](void* dst, std::size_t n) -> bool {
                    if (n > raw.size() - pos) return false;
                    std::memcpy(dst, raw.data() + pos, n);
                    pos += n;
                    return true;
                };
                std::uint32_t magic = 0, version = 0, count = 0;
                if (take(&magic, 4) && take(&version, 4) && take(&count, 4) &&
                    magic == DiskCacheMagic && version == DiskCacheVersion && count <= MaxIconPaths) {
                    for (std::uint32_t i = 0; i < count; ++i) {
                        std::uint32_t pathChars = 0, pixelSize = 0, width = 0, height = 0;
                        std::uint64_t fileSize = 0, fileMtime = 0;
                        if (!take(&pathChars, 4) || !pathChars || pathChars > 32767) break;
                        std::wstring path(pathChars, L'\0');
                        if (!take(path.data(), static_cast<std::size_t>(pathChars) * sizeof(wchar_t))) break;
                        if (!take(&pixelSize, 4) || !take(&width, 4) || !take(&height, 4) ||
                            !take(&fileSize, 8) || !take(&fileMtime, 8)) break;
                        if (!pixelSize || pixelSize > 256 || !width || !height || width > 256 || height > 256) break;
                        auto bitmap = std::make_shared<WidgetBitmap>();
                        bitmap->width = width;
                        bitmap->height = height;
                        bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
                        if (!take(bitmap->pixels.data(), bitmap->pixels.size() * sizeof(std::uint32_t))) break;
                        if ((!Local(path) && !IsDockShellTarget(path)) || !ValidPremultiplied(*bitmap)) continue;
                        const auto stamp = ReadFileStamp(path);
                        if (!stamp.valid || stamp.size != fileSize || stamp.mtime != fileMtime) continue;
                        CachedIcon entry;
                        entry.pixels = std::move(bitmap);
                        entry.requestedSize = pixelSize;
                        entry.fileSize = fileSize;
                        entry.fileMtime = fileMtime;
                        loaded.insert_or_assign(std::move(path), std::move(entry));
                    }
                }
            }
        }
        std::lock_guard<std::mutex> lock(mutex);
        diskCachePath = std::move(file);
        coldDiskCache = std::move(loaded);
        diskDirty = false;
    }
    static void WriteDiskCache(const std::filesystem::path& path, const std::vector<DiskRecord>& records) {
        if (path.empty() || records.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return;
        std::vector<unsigned char> buffer;
        buffer.reserve(1024 * 256);
        const auto append = [&](const void* data, std::size_t n) {
            const auto offset = buffer.size();
            buffer.resize(offset + n);
            std::memcpy(buffer.data() + offset, data, n);
        };
        const std::uint32_t magic = DiskCacheMagic, version = DiskCacheVersion;
        const std::uint32_t count = static_cast<std::uint32_t>(std::min<std::size_t>(records.size(), MaxIconPaths));
        append(&magic, 4);
        append(&version, 4);
        append(&count, 4);
        std::uint32_t writtenCount = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& rec = records[i];
            if (!rec.pixels || rec.path.empty() || rec.path.size() > 32767) continue;
            const std::size_t entryBytes = 4 + rec.path.size() * sizeof(wchar_t) + 28 + rec.pixels->pixels.size() * 4;
            if (buffer.size() + entryBytes > DiskCacheMaxBytes) break;
            const std::uint32_t pathChars = static_cast<std::uint32_t>(rec.path.size());
            const std::uint32_t pixelSize = rec.pixelSize;
            const std::uint32_t width = rec.pixels->width;
            const std::uint32_t height = rec.pixels->height;
            append(&pathChars, 4);
            append(rec.path.data(), static_cast<std::size_t>(pathChars) * sizeof(wchar_t));
            append(&pixelSize, 4);
            append(&width, 4);
            append(&height, 4);
            append(&rec.fileSize, 8);
            append(&rec.fileMtime, 8);
            append(rec.pixels->pixels.data(), rec.pixels->pixels.size() * sizeof(std::uint32_t));
            ++writtenCount;
        }
        std::memcpy(buffer.data() + 8, &writtenCount, 4);
        const auto temporary = std::filesystem::path(path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp");
        HANDLE out = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        const bool ok = WriteFile(out, buffer.data(), static_cast<DWORD>(buffer.size()), &written, nullptr) &&
                        written == buffer.size();
        CloseHandle(out);
        if (!ok || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(temporary.c_str());
        }
    }
    // Called under mutex. Active paths never lose their pixels to another tab.
    void Trim(){
        const auto budget=std::max(MaxIconPaths,wanted.size());
        if(cache.size()>budget+1){
            std::vector<decltype(cache)::iterator> inactive;
            for(auto it=cache.begin();it!=cache.end();++it)
                if(!wanted.count(it->first))inactive.push_back(it);
            const auto expired=std::min(inactive.size(),cache.size()-budget);
            std::partial_sort(inactive.begin(),inactive.begin()+expired,inactive.end(),
                [](auto a,auto b){return a->second.used<b->second.used;});
            for(std::size_t i=0;i<expired;++i){
                attempts.erase(inactive[i]->first);
                cache.erase(inactive[i]);
            }
        }
        while(cache.size()>budget){
            auto oldest=cache.end();
            for(auto it=cache.begin();it!=cache.end();++it)
                if(!wanted.count(it->first)&&(oldest==cache.end()||it->second.used<oldest->second.used))oldest=it;
            if(oldest==cache.end())break;
            attempts.erase(oldest->first);cache.erase(oldest);
        }
    }
    bool SetPaths(const std::vector<std::wstring>& paths,Notify nextNotify,unsigned pixelSize){
        if(!pixelSize||pixelSize>256)return false;
        std::set<std::wstring> nextWanted;
        for(const auto& path:paths){
            if(!Local(path)&&!IsDockShellTarget(path))return false;
            nextWanted.insert(path);
        }
        // Count unique paths: the Dock often supplies the same executable via
        // pinned, running and launchpad entries. Validate before touching the
        // live cache so a rejected update keeps the previous icons.
        if(nextWanted.size()>maxWanted)return false;
        if(nextWanted.empty()&&!keepRecent){Stop();return true;}
        bool launch=false,reap=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            wanted=std::move(nextWanted);notify=std::move(nextNotify);
            if(pixelSize!=requestedSize){requestedSize=pixelSize;attempts.clear();}
            // Promote any matching pre-loaded disk-cache entries into the live
            // cache so Frame 1 and Launchpad hits need zero Shell extraction.
            if (!coldDiskCache.empty()) {
                for (const auto& path : wanted) {
                    if (cache.count(path)) continue;
                    const auto cold = coldDiskCache.find(path);
                    if (cold != coldDiskCache.end() && cold->second.pixels) {
                        auto promoted = cold->second;
                        promoted.used = ++useSerial;
                        cache.emplace(path, std::move(promoted));
                    }
                }
            }
            for(auto it=cache.begin();it!=cache.end();){
                if(!keepRecent&&!wanted.count(it->first))it=cache.erase(it);
                else{if(wanted.count(it->first))it->second.used=++useSerial;++it;}
            }
            Trim();
            for(auto it=attempts.begin();it!=attempts.end();){
                if(!wanted.count(it->first)&&(!keepRecent||!cache.count(it->first)))it=attempts.erase(it);else ++it;
            }
            queue.clear();
            std::set<std::wstring_view> queued;
            for(const auto& path:paths){
                const auto found=cache.find(path);
                if((found==cache.end()||found->second.requestedSize!=requestedSize)&&
                   !(path==loading&&loadingSize==requestedSize)&&
                   queued.insert(path).second)queue.push_back(path);
            }
            // The worker changes accepting under this same lock before ending
            // an empty batch. No enqueue can fall between that check and exit.
            reap=worker.joinable()&&!accepting;
            launch=!queue.empty()&&!accepting;
            if(launch)accepting=true;
        }
        if(reap)worker.join();
        if(launch){
            cancelled=false;
            std::promise<bool> ready;auto initialized=ready.get_future();
            try{
                worker=std::thread([this,ready=std::move(ready)]()mutable{Run(std::move(ready));});
            }catch(...){Stop();return false;}
            if(!initialized.get()){Stop();return false;}
        }
        return true;
    }
    void Run(std::promise<bool> ready){
        OrganizerIconExtractor extractor;
        ++workers;ready.set_value(true);
        std::filesystem::path savePath;
        std::vector<DiskRecord> toPersist;
        for(;;){
            std::wstring path;unsigned pixelSize=0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if(cancelled||queue.empty()){
                    accepting=false;
                    if (!cancelled && diskDirty && !diskCachePath.empty()) {
                        savePath = diskCachePath;
                        diskDirty = false;
                        std::map<std::wstring, DiskRecord> merged;
                        for (const auto& [k, v] : coldDiskCache) {
                            if (v.pixels) merged[k] = {k, v.requestedSize, v.fileSize, v.fileMtime, v.pixels};
                        }
                        for (const auto& [k, v] : cache) {
                            if (v.pixels) merged[k] = {k, v.requestedSize, v.fileSize, v.fileMtime, v.pixels};
                        }
                        toPersist.reserve(merged.size());
                        for (auto& [k, rec] : merged) toPersist.push_back(std::move(rec));
                    }
                    break;
                }
                path=std::move(queue.front());queue.pop_front();loading=path;
                pixelSize=requestedSize;loadingSize=pixelSize;
                ++attempts[path];
            }
            std::shared_ptr<const WidgetBitmap> pixels;
            try{pixels=loader?loader(path,cancelled,pixelSize):extractor.Read(path,cancelled,pixelSize);}catch(...){}
            // Keep the bound even for an injected or faulty decoder.
            if(pixels&&(!pixels->width||!pixels->height||pixels->width>256||pixels->height>256||
                pixels->pixels.size()!=static_cast<std::size_t>(pixels->width)*pixels->height))pixels.reset();
            FileStamp stamp;
            if (pixels && !diskCachePath.empty()) stamp = ReadFileStamp(path);
            Notify callback;
            {
                std::lock_guard<std::mutex> lock(mutex);
                loading.clear();loadingSize=0;
                if(cancelled){accepting=false;break;}
                const bool active=wanted.count(path)!=0;
                if((active||keepRecent)&&pixelSize==requestedSize){
                    // A cold Shell lookup may fail once. Retry only inside this
                    // finite batch; a permanent miss must not retain a worker
                    // or restart extraction on every repaint.
                    if(!pixels&&active&&attempts[path]%2==1&&attempts[path]<6)queue.push_back(path);
                    else{
                        auto& entry=cache[path];
                        if(pixels){
                            entry.pixels=std::move(pixels);
                            if (stamp.valid) {
                                entry.fileSize = stamp.size;
                                entry.fileMtime = stamp.mtime;
                                if (!diskCachePath.empty()) {
                                    coldDiskCache[path] = entry;
                                    diskDirty = true;
                                }
                            }
                        }
                        entry.used=++useSerial;
                        entry.retryAfter=GetTickCount64()+(attempts[path]<=2?5000:30000);
                        entry.requestedSize=pixelSize;if(active)callback=notify;
                        Trim();
                    }
                }
            }
            if(callback){try{callback();}catch(...){}}
        }
        extractor.Stop();
        if (!savePath.empty() && !toPersist.empty()) {
            try { WriteDiskCache(savePath, toPersist); } catch (...) {}
        }
        --workers;
    }
    bool RetryMissing(){
        std::vector<std::wstring> paths;Notify callback;unsigned size=0;bool retry=false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for(auto& [path,entry]:cache)
                if(wanted.count(path)&&!entry.pixels&&entry.requestedSize==requestedSize&&attempts[path]<6&&GetTickCount64()>=entry.retryAfter){
                    entry.requestedSize=0;retry=true;
                }
            if(!retry)return true;
            paths.assign(wanted.begin(),wanted.end());callback=notify;size=requestedSize;
        }
        return SetPaths(paths,std::move(callback),size);
    }
    void Suspend(){
        cancelled=true;
        if(worker.joinable())worker.join();
        std::lock_guard<std::mutex> lock(mutex);
        wanted.clear();queue.clear();loading.clear();loadingSize=0;notify={};accepting=false;
    }
    void Stop(){
        Suspend();
        std::lock_guard<std::mutex> lock(mutex);
        cache.clear();coldDiskCache.clear();attempts.clear();diskDirty=false;
    }
    std::shared_ptr<const WidgetBitmap> Find(const std::wstring& path)const{
        std::lock_guard<std::mutex> lock(mutex);
        if(const auto it=cache.find(path);it!=cache.end()&&it->second.pixels)return it->second.pixels;
        if(const auto cold=coldDiskCache.find(path);cold!=coldDiskCache.end()&&cold->second.pixels)return cold->second.pixels;
        return nullptr;
    }
    Loader loader;const bool keepRecent;const std::size_t maxWanted;Notify notify;std::thread worker;
    mutable std::mutex mutex;bool accepting=false;
    std::atomic_bool cancelled{false};
    std::set<std::wstring> wanted;
    std::map<std::wstring,CachedIcon> cache;
    std::map<std::wstring,CachedIcon> coldDiskCache;
    std::filesystem::path diskCachePath;
    bool diskDirty=false;
    std::map<std::wstring,unsigned> attempts;
    std::deque<std::wstring> queue;std::wstring loading;
    unsigned requestedSize=64,loadingSize=0;
    std::uint64_t useSerial=0;
};
OrganizerIconCache::OrganizerIconCache(Loader loader,bool keepRecent,std::size_t maxWanted)
    :impl_(std::make_unique<Impl>(std::move(loader),keepRecent,maxWanted)){}
OrganizerIconCache::~OrganizerIconCache()=default;
void OrganizerIconCache::ConfigureDiskCache(std::filesystem::path file){impl_->ConfigureDiskCache(std::move(file));}
bool OrganizerIconCache::SetPaths(const std::vector<std::wstring>& paths,Notify notify,unsigned pixelSize){return impl_->SetPaths(paths,std::move(notify),pixelSize);}
bool OrganizerIconCache::RetryMissing(){return impl_->RetryMissing();}
std::shared_ptr<const WidgetBitmap> OrganizerIconCache::Find(const std::wstring& path)const{return impl_->Find(path);}
std::size_t OrganizerIconCache::CachedPaths()const{std::lock_guard<std::mutex> lock(impl_->mutex);return impl_->cache.size();}
void OrganizerIconCache::Suspend(){impl_->Suspend();}
void OrganizerIconCache::Stop(){impl_->Stop();}
unsigned OrganizerIconCache::ActiveWorkers(){return workers.load();}
}
