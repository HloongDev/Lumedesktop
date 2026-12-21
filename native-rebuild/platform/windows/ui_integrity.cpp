#include "platform/windows/ui_integrity.h"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <set>
#include <thread>

namespace lume::platform::windows {
namespace {
#include "ui_integrity_manifest.h"
namespace fs=std::filesystem;
std::wstring Native(const fs::path& path){
    auto text=path.wstring();std::replace(text.begin(),text.end(),L'/',L'\\');
    if(text.rfind(L"\\\\?\\",0)==0)return text;
    if(text.rfind(L"\\\\",0)==0)return L"\\\\?\\UNC\\"+text.substr(2);
    return L"\\\\?\\"+text;
}
struct Handle {
    HANDLE value=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE file):value(file){}
    ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
struct Sha256Algorithm {
    BCRYPT_ALG_HANDLE handle=nullptr;
    DWORD objectSize=0;
    Sha256Algorithm(){
        if(BCryptOpenAlgorithmProvider(&handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0){handle=nullptr;return;}
        DWORD copied=0;
        if(BCryptGetProperty(handle,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objectSize),sizeof(objectSize),&copied,0)<0||!objectSize){
            BCryptCloseAlgorithmProvider(handle,0);handle=nullptr;
        }
    }
    ~Sha256Algorithm(){if(handle)BCryptCloseAlgorithmProvider(handle,0);}
    bool Valid()const{return handle!=nullptr;}
};
struct ReusableHash {
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    DWORD objectSize=0;
    std::vector<UCHAR> object;
    std::array<unsigned char,65536> buffer{};
    explicit ReusableHash(const Sha256Algorithm& provider):algorithm(provider.handle),objectSize(provider.objectSize),object(provider.objectSize){}
    std::string DigestFile(HANDLE file){
        if(!algorithm)return {};
        BCRYPT_HASH_HANDLE hash=nullptr;
        if(BCryptCreateHash(algorithm,&hash,object.data(),objectSize,nullptr,0,0)<0)return {};
        bool ok=true;DWORD read=0;
        for(;;){
            if(!ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&read,nullptr)){ok=false;break;}
            if(!read)break;
            if(BCryptHashData(hash,buffer.data(),read,0)<0){ok=false;break;}
        }
        std::array<UCHAR,32> digest{};
        if(ok)ok=BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)>=0;
        BCryptDestroyHash(hash);
        if(!ok)return {};
        std::string text;text.reserve(64);constexpr char hex[]="0123456789abcdef";
        for(const auto byte:digest){text+=hex[byte>>4];text+=hex[byte&15];}
        return text;
    }
    std::string DigestBytes(const void* data,ULONG length){
        if(!algorithm)return {};
        BCRYPT_HASH_HANDLE hash=nullptr;
        if(BCryptCreateHash(algorithm,&hash,object.data(),objectSize,nullptr,0,0)<0)return {};
        bool ok=BCryptHashData(hash,static_cast<PUCHAR>(const_cast<void*>(data)),length,0)>=0;
        std::array<UCHAR,32> digest{};
        if(ok)ok=BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)>=0;
        BCryptDestroyHash(hash);
        if(!ok)return {};
        std::string text;text.reserve(64);constexpr char hex[]="0123456789abcdef";
        for(const auto byte:digest){text+=hex[byte>>4];text+=hex[byte&15];}
        return text;
    }
};
bool Relative(const UiIntegrityEntry& entry){
    if(entry.relative.empty()||entry.relative.size()>240||entry.relative.find_first_of(L"\\:")!=entry.relative.npos||
       entry.sha256.size()!=64||entry.sha256.find_first_not_of("0123456789abcdef")!=entry.sha256.npos||entry.bytes>64ULL*1024*1024)return false;
    const fs::path path(entry.relative);
    if(path.is_absolute()||path.has_root_path())return false;
    for(const auto& part:path)if(part.empty()||part==L"."||part==L".."||part.native().back()==L'.'||part.native().back()==L' ')return false;
    return true;
}
bool Directory(const fs::path& root,bool create){
    if(!root.is_absolute())return false;
    auto current=root.root_path();
    for(const auto& part:root.relative_path()){
        if(part==L"."||part==L"..")return false;
        current/=part;
        auto attributes=GetFileAttributesW(Native(current).c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES&&create){
            if(!CreateDirectoryW(Native(current).c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
            attributes=GetFileAttributesW(Native(current).c_str());
        }
        if(attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    }
    return true;
}
bool RelativeDirectory(const fs::path& verifiedRoot,const fs::path& relativeDir){
    auto current=verifiedRoot;
    for(const auto& part:relativeDir){
        if(part==L"."||part==L"..")return false;
        current/=part;
        const auto attributes=GetFileAttributesW(Native(current).c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    }
    return true;
}
bool MatchesFile(ReusableHash& hasher,const fs::path& path,const UiIntegrityEntry& entry){
    Handle file(CreateFileW(Native(path).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(file.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(file.value,&info)||
        (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
        ((static_cast<std::uint64_t>(info.nFileSizeHigh)<<32)|info.nFileSizeLow)!=entry.bytes)return false;
    return hasher.DigestFile(file.value)==entry.sha256;
}
bool Matches(ReusableHash& hasher,const fs::path& root,const UiIntegrityEntry& entry){
    const auto path=root/fs::path(entry.relative);
    if(!Directory(path.parent_path(),false))return false;
    return MatchesFile(hasher,path,entry);
}
struct VerifyBatch {
    std::size_t damaged=0;
    std::wstring firstFailed;
};
VerifyBatch VerifyTree(const Sha256Algorithm& provider,const fs::path& root,
                       const std::vector<UiIntegrityEntry>& entries,bool stopOnFailure){
    VerifyBatch out;
    if(!provider.Valid()||!Directory(root,false)){
        out.damaged=entries.size();
        if(!entries.empty())out.firstFailed=entries.front().relative;
        return out;
    }
    // Check each unique relative parent directory once instead of re-walking
    // every ancestor component for all 715+ files.
    std::set<std::wstring> checkedDirs;
    std::set<std::wstring> badDirs;
    for(const auto& entry:entries){
        const auto relParent=fs::path(entry.relative).parent_path();
        const auto key=relParent.wstring();
        if(key.empty()||!checkedDirs.insert(key).second)continue;
        if(!RelativeDirectory(root,relParent))badDirs.insert(key);
    }
    const std::size_t n=entries.size();
    std::vector<unsigned char> ok(n,0);
    const auto workerCount=n<16?std::size_t{1}:std::min<std::size_t>(4,std::max<std::size_t>(1,std::thread::hardware_concurrency()));
    if(workerCount<=1){
        ReusableHash hasher(provider);
        for(std::size_t i=0;i<n;++i){
            const auto relParent=fs::path(entries[i].relative).parent_path().wstring();
            const bool matched=!badDirs.count(relParent)&&MatchesFile(hasher,root/fs::path(entries[i].relative),entries[i]);
            ok[i]=matched?1:0;
            if(!matched&&stopOnFailure){out.damaged=1;out.firstFailed=entries[i].relative;return out;}
        }
    }else{
        std::atomic<std::size_t> cursor{0};
        std::atomic<bool> failed{false};
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        for(std::size_t t=0;t<workerCount;++t){
            threads.emplace_back([&]{
                ReusableHash hasher(provider);
                for(;;){
                    if(stopOnFailure&&failed.load(std::memory_order_relaxed))break;
                    const auto i=cursor.fetch_add(1,std::memory_order_relaxed);
                    if(i>=n)break;
                    const auto relParent=fs::path(entries[i].relative).parent_path().wstring();
                    const bool matched=!badDirs.count(relParent)&&MatchesFile(hasher,root/fs::path(entries[i].relative),entries[i]);
                    ok[i]=matched?1:0;
                    if(!matched)failed.store(true,std::memory_order_relaxed);
                }
            });
        }
        for(auto& thread:threads)thread.join();
    }
    for(std::size_t i=0;i<n;++i){
        if(!ok[i]){
            if(out.firstFailed.empty())out.firstFailed=entries[i].relative;
            ++out.damaged;
        }
    }
    return out;
}
bool CopyVerified(ReusableHash& hasher,const fs::path& source,const fs::path& cache,const UiIntegrityEntry& entry){
    const auto from=source/fs::path(entry.relative),to=cache/fs::path(entry.relative);
    if(!Directory(from.parent_path(),false)||!Directory(to.parent_path(),true))return false;
    // Bound the snapshot before writing. It remains pinned against concurrent
    // write/delete and is checked again before the atomic destination rename.
    Handle input(CreateFileW(Native(from).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(input.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(input.value,&info)||
        (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||
        ((static_cast<std::uint64_t>(info.nFileSizeHigh)<<32)|info.nFileSizeLow)!=entry.bytes)return false;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(entry.bytes));DWORD count=0;
    if(!bytes.empty()&&(!ReadFile(input.value,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr)||count!=bytes.size()))return false;
    if(hasher.DigestBytes(bytes.data(),static_cast<ULONG>(bytes.size()))!=entry.sha256)return false;
    const auto temporary=to.wstring()+L".repair-"+std::to_wstring(GetCurrentProcessId())+L".tmp";
    bool written=false;
    {
        Handle output(CreateFileW(Native(temporary).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr));
        if(output.value==INVALID_HANDLE_VALUE)return false;
        written=WriteFile(output.value,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr)&&
            count==bytes.size()&&FlushFileBuffers(output.value);
    }
    if(!written){DeleteFileW(Native(temporary).c_str());return false;}
    const auto attributes=GetFileAttributesW(Native(to).c_str());
    if(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){DeleteFileW(Native(temporary).c_str());return false;}
    if(!MoveFileExW(Native(temporary).c_str(),Native(to).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        DeleteFileW(Native(temporary).c_str());return false;
    }
    return Matches(hasher,cache,entry);
}
}
const std::vector<UiIntegrityEntry>& BuiltUiManifest(){return UiIntegrityEntries;}
const char* BuiltUiIdentity(){return UiIntegrityId;}
UiIntegrityResult PrepareUiDirectory(const fs::path& ui,const fs::path& backup,const fs::path& cache,
    const std::vector<UiIntegrityEntry>& entries){
    UiIntegrityResult result;
    if(entries.empty()){result.failedFile=L"UI manifest";return result;}
    for(const auto& entry:entries)if(!Relative(entry)){result.failedFile=L"UI manifest";return result;}
    Sha256Algorithm provider;
    if(!provider.Valid()){result.failedFile=entries.front().relative;result.damaged=static_cast<unsigned>(entries.size());return result;}
    const auto primary=VerifyTree(provider,ui,entries,false);
    result.damaged=static_cast<unsigned>(primary.damaged);
    result.failedFile=primary.firstFailed;
    if(!result.damaged){result.directory=ui;return result;}
    // The installer already flushed and verified this independent copy. Prefer
    // it directly when intact: recovery must not copy the entire asset tree at boot.
    if(!backup.empty()&&VerifyTree(provider,backup,entries,true).damaged==0){result.directory=backup;result.recovered=true;result.failedFile.clear();return result;}
    if(cache.empty())return result;
    const bool cached=VerifyTree(provider,cache,entries,true).damaged==0;
    if(!cached){
        if(!Directory(cache,true))return result;
        ReusableHash hasher(provider);
        for(const auto& entry:entries){
            if(Matches(hasher,cache,entry))continue;
            const auto source=Matches(hasher,ui,entry)?ui:backup;
            if(!Matches(hasher,source,entry)||!CopyVerified(hasher,source,cache,entry)){result.failedFile=entry.relative;return result;}
        }
    }
    result.directory=cache;result.recovered=true;result.failedFile.clear();return result;
}
}
