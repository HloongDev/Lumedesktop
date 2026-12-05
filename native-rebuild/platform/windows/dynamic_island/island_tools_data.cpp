#include "platform/windows/dynamic_island/island_tools_data.h"
#include "platform/windows/text_util.h"
#include "vendor/nlohmann/json.hpp"
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;
constexpr std::size_t MaxImage=64u*1024u*1024u,HistoryBudget=96u*1024u*1024u,DiskLimit=128u*1024u*1024u;
UINT PngFormat(){static const auto format=RegisterClipboardFormatW(L"PNG");return format;}
UINT EffectFormat(){static const auto format=RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);return format;}
struct ClipboardLease { bool open=false; ~ClipboardLease(){if(open)CloseClipboard();} };
std::vector<unsigned char> ClipboardBytes(UINT format){
    const auto handle=GetClipboardData(format);const auto size=handle?GlobalSize(handle):0;
    if(!size||size>MaxImage)return {};
    const auto* bytes=static_cast<const unsigned char*>(GlobalLock(handle));if(!bytes)return {};
    std::vector<unsigned char> result(bytes,bytes+size);GlobalUnlock(handle);return result;
}
bool Data(UINT format,const void* bytes,std::size_t size){
    if(!format||!size||size>MaxImage)return false;
    const auto block=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,size);if(!block)return false;
    auto* dest=GlobalLock(block);if(!dest){GlobalFree(block);return false;}
    std::memcpy(dest,bytes,size);GlobalUnlock(block);
    if(SetClipboardData(format,block))return true;
    GlobalFree(block);return false;
}
bool ImageFrame(const std::vector<unsigned char>& image,IslandClip::ImageType type,ComPtr<IWICImagingFactory>& factory,ComPtr<IWICBitmapFrameDecode>& frame){
    if(image.empty()||image.size()>MaxImage)return false;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))return false;
    std::vector<unsigned char> bmp;
    const unsigned char* encoded=image.data();std::size_t size=image.size();
    if(type!=IslandClip::ImageType::Png){
        if(size<sizeof(BITMAPINFOHEADER))return false;
        BITMAPINFOHEADER header{};std::memcpy(&header,encoded,sizeof(header));
        if(header.biSize<40||header.biSize>124||header.biSize>size||header.biPlanes!=1||header.biWidth<=0||!header.biHeight||header.biHeight==LONG_MIN||
           (header.biBitCount!=1&&header.biBitCount!=4&&header.biBitCount!=8&&header.biBitCount!=16&&header.biBitCount!=24&&header.biBitCount!=32))return false;
        const auto colors=header.biClrUsed?header.biClrUsed:(header.biBitCount<=8?1u<<header.biBitCount:0);
        const std::size_t masks=header.biSize==40?(header.biCompression==BI_BITFIELDS?12:header.biCompression==6?16:0):0;
        const std::size_t offset=header.biSize+masks+static_cast<std::size_t>(colors)*4;
        if(offset>=size)return false;
        BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfSize=static_cast<DWORD>(size+sizeof(file));file.bfOffBits=static_cast<DWORD>(offset+sizeof(file));
        bmp.resize(sizeof(file)+size);std::memcpy(bmp.data(),&file,sizeof(file));std::memcpy(bmp.data()+sizeof(file),encoded,size);
        encoded=bmp.data();size=bmp.size();
    }
    ComPtr<IStream> stream;
    const auto memory=GlobalAlloc(GMEM_MOVEABLE,size);if(!memory)return false;
    auto* data=GlobalLock(memory);if(!data){GlobalFree(memory);return false;}
    std::memcpy(data,encoded,size);GlobalUnlock(memory);
    if(FAILED(CreateStreamOnHGlobal(memory,TRUE,&stream))){GlobalFree(memory);return false;}
    ComPtr<IWICBitmapDecoder> decoder;
    if(FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))||FAILED(decoder->GetFrame(0,&frame)))return false;
    UINT width=0,height=0;
    return SUCCEEDED(frame->GetSize(&width,&height))&&width&&height&&width<=16384&&height<=16384&&static_cast<std::uint64_t>(width)*height<=MaxImage/4;
}
bool Thumbnail(IslandClip& clip){
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmapFrameDecode> frame;
    if(!ImageFrame(clip.image,clip.imageType,factory,frame))return false;
    frame->GetSize(&clip.imageWidth,&clip.imageHeight);
    const float scale=std::min(64.f/clip.imageWidth,64.f/clip.imageHeight);
    const UINT width=std::max(1u,static_cast<UINT>(clip.imageWidth*scale)),height=std::max(1u,static_cast<UINT>(clip.imageHeight*scale));
    ComPtr<IWICBitmapScaler> scaler;ComPtr<IWICFormatConverter> converter;
    if(FAILED(factory->CreateBitmapScaler(&scaler))||FAILED(scaler->Initialize(frame.Get(),width,height,WICBitmapInterpolationModeFant))||
       FAILED(factory->CreateFormatConverter(&converter))||FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    auto bitmap=std::make_shared<WidgetBitmap>();bitmap->width=width;bitmap->height=height;bitmap->pixels.resize(static_cast<std::size_t>(width)*height);
    if(FAILED(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(bitmap->pixels.size()*4),reinterpret_cast<BYTE*>(bitmap->pixels.data()))))return false;
    clip.thumbnail=std::move(bitmap);return true;
}
std::vector<unsigned char> PngDib(const std::vector<unsigned char>& png){
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmapFrameDecode> frame;
    if(!ImageFrame(png,IslandClip::ImageType::Png,factory,frame))return {};
    UINT width=0,height=0;frame->GetSize(&width,&height);
    if(static_cast<std::uint64_t>(width)*height*4+sizeof(BITMAPV5HEADER)>MaxImage)return {};
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(factory->CreateFormatConverter(&converter))||FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return {};
    BITMAPV5HEADER header{};header.bV5Size=sizeof(header);header.bV5Width=width;header.bV5Height=-static_cast<LONG>(height);header.bV5Planes=1;header.bV5BitCount=32;
    header.bV5Compression=BI_BITFIELDS;header.bV5SizeImage=width*height*4;header.bV5RedMask=0x00ff0000;header.bV5GreenMask=0x0000ff00;
    header.bV5BlueMask=0x000000ff;header.bV5AlphaMask=0xff000000;header.bV5CSType=LCS_sRGB;
    std::vector<unsigned char> bytes(sizeof(header)+header.bV5SizeImage);std::memcpy(bytes.data(),&header,sizeof(header));
    if(FAILED(converter->CopyPixels(nullptr,width*4,header.bV5SizeImage,bytes.data()+sizeof(header))))return {};
    return bytes;
}
bool FilePathsValid(const std::vector<std::wstring>& paths){
    return !paths.empty()&&paths.size()<=200&&std::all_of(paths.begin(),paths.end(),[](const auto& path){return !path.empty()&&path.size()<=32760&&path.find(L'\0')==std::wstring::npos;});
}
std::size_t Weight(const IslandClip& clip){std::size_t total=std::max(clip.image.size(),clip.imageBytes)+clip.text.size()*2;for(const auto& p:clip.files)total+=p.size()*2;return total;}
std::uint64_t ImageHash(const std::vector<unsigned char>& bytes){
    std::uint64_t hash=0x9e3779b97f4a7c15ull^bytes.size();std::size_t i=0;
    for(;i+8<=bytes.size();i+=8){std::uint64_t word;std::memcpy(&word,bytes.data()+i,8);hash=(hash^word)*0xff51afd7ed558ccdull;hash^=hash>>32;}
    for(;i<bytes.size();++i)hash=(hash^bytes[i])*0x100000001b3ull;
    return hash^(hash>>29);
}
// Records the identity that still compares equal after the bytes left RAM.
void SealImage(IslandClip& clip){if(!clip.image.empty()){clip.imageBytes=clip.image.size();clip.imageHash=ImageHash(clip.image);}}
bool WriteProtected(const std::filesystem::path& file,const unsigned char* data,std::size_t size){
    DATA_BLOB source{static_cast<DWORD>(size),const_cast<BYTE*>(data)},encrypted{};
    if(!CryptProtectData(&source,L"Lume island tools",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&encrypted))return false;
    struct Release{BYTE* p;~Release(){LocalFree(p);}}release{encrypted.pbData};
    std::error_code error;std::filesystem::create_directories(file.parent_path(),error);if(error)return false;
    const auto temporary=file.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    HANDLE handle=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);if(handle==INVALID_HANDLE_VALUE)return false;
    DWORD written=0;const bool ok=WriteFile(handle,encrypted.pbData,encrypted.cbData,&written,nullptr)&&written==encrypted.cbData&&FlushFileBuffers(handle);CloseHandle(handle);
    if(ok&&MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
    DeleteFileW(temporary.c_str());return false;
}
// Hands the decrypted bytes to use(data,size) and wipes them afterwards.
template<class Use> bool ReadProtected(const std::filesystem::path& file,std::size_t limit,Use&& use){
    std::ifstream input(file,std::ios::binary|std::ios::ate);if(!input)return false;const auto length=input.tellg();
    if(length<=0||static_cast<std::uint64_t>(length)>limit)return false;
    std::vector<BYTE> bytes(static_cast<std::size_t>(length));input.seekg(0);if(!input.read(reinterpret_cast<char*>(bytes.data()),length))return false;
    DATA_BLOB source{static_cast<DWORD>(bytes.size()),bytes.data()},plain{};
    if(!CryptUnprotectData(&source,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&plain))return false;
    struct Release{BYTE* p;DWORD n;~Release(){SecureZeroMemory(p,n);LocalFree(p);}}release{plain.pbData,plain.cbData};
    if(plain.cbData>limit)return false;
    use(static_cast<const BYTE*>(plain.pbData),static_cast<std::size_t>(plain.cbData));return true;
}
// One encrypted file per image clip, so history images do not stay in RAM.
// The UI thread queues bytes; only the storage worker creates or deletes files.
struct ImageFiles {
    using Bytes=std::shared_ptr<const std::vector<unsigned char>>;
    std::filesystem::path folder;std::mutex mutex;
    std::unordered_map<std::uint64_t,Bytes> pending;
    std::size_t pendingBytes=0;
    explicit ImageFiles(std::filesystem::path value):folder(std::move(value)){}
    std::filesystem::path File(std::uint64_t id) const {return folder/(std::to_wstring(id)+L".bin");}
    bool Put(std::uint64_t id,std::vector<unsigned char>& bytes){
        std::lock_guard<std::mutex> lock(mutex);
        const auto found=pending.find(id);
        const auto oldSize=found==pending.end()?0:found->second->size();
        const auto retained=pendingBytes-oldSize;
        if(bytes.size()>HistoryBudget-retained)return false;
        auto image=std::make_shared<const std::vector<unsigned char>>(std::move(bytes));
        const auto size=image->size();
        pending.insert_or_assign(id,std::move(image));
        pendingBytes=retained+size;
        return true;
    }
    void DiscardRemoved(const std::unordered_set<std::uint64_t>& keep){
        std::lock_guard<std::mutex> lock(mutex);
        for(auto it=pending.begin();it!=pending.end();){
            if(keep.count(it->first)){
                ++it;
                continue;
            }
            pendingBytes-=it->second->size();
            it=pending.erase(it);
        }
    }
    bool Waiting(std::uint64_t id){std::lock_guard<std::mutex> lock(mutex);return pending.count(id)!=0;}
    bool Has(std::uint64_t id){
        if(Waiting(id))return true;
        std::error_code error;return std::filesystem::is_regular_file(File(id),error);
    }
    std::vector<unsigned char> Get(std::uint64_t id){
        Bytes waiting;
        {std::lock_guard<std::mutex> lock(mutex);if(const auto found=pending.find(id);found!=pending.end())waiting=found->second;}
        if(waiting)return *waiting;
        std::vector<unsigned char> result;
        ReadProtected(File(id),MaxImage+65536,[&](const BYTE* data,std::size_t size){if(size<=MaxImage)result.assign(data,data+size);});
        return result;
    }
    void Write(std::uint64_t id){
        Bytes image;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto found=pending.find(id);
            if(found==pending.end())return;
            image=found->second;
        }
        // Keep only the image actually being written alive outside the queue.
        if(!WriteProtected(File(id),image->data(),image->size()))return;
        std::lock_guard<std::mutex> lock(mutex);
        if(const auto found=pending.find(id);found!=pending.end()&&found->second==image){
            pendingBytes-=image->size();
            pending.erase(found);
        }
    }
    // Runs before writing this snapshot. All files present belong to earlier passes.
    void Collect(const std::unordered_set<std::uint64_t>& keep){
        std::error_code error;
        for(std::filesystem::directory_iterator it(folder,error),end;!error&&it!=end;it.increment(error)){
            const auto name=it->path().filename().wstring();
            const auto digits=name.find_first_not_of(L"0123456789");
            if(digits==0||digits==std::wstring::npos||digits>20)continue;
            const auto tail=name.substr(digits);
            const bool temporary=tail.size()>8&&tail.compare(0,5,L".bin.")==0&&tail.compare(tail.size()-4,4,L".tmp")==0;
            if(tail!=L".bin"&&!temporary)continue;
            const auto id=std::wcstoull(name.c_str(),nullptr,10);
            if(temporary||(!keep.count(id)&&!Waiting(id)))DeleteFileW(it->path().c_str());
        }
    }
};
}
bool IslandClip::Same(const IslandClip& other) const {
    if(kind!=other.kind||text!=other.text||files!=other.files||effect!=other.effect||imageType!=other.imageType)return false;
    const auto size=[](const IslandClip& clip){return clip.image.empty()?clip.imageBytes:clip.image.size();};
    if(size(*this)!=size(other))return false;
    if(!image.empty()&&!other.image.empty())return image==other.image;
    const auto hash=[](const IslandClip& clip){return clip.image.empty()||clip.imageBytes==clip.image.size()?clip.imageHash:ImageHash(clip.image);};
    return hash(*this)==hash(other);
}
std::vector<unsigned char> IslandClip::ImageData() const {return image.empty()&&loadImage?loadImage():image;}
IslandClipboardRead ReadIslandClipboard(HWND owner,IslandClip& output){
    ClipboardLease lease;lease.open=OpenClipboard(owner)!=FALSE;if(!lease.open)return IslandClipboardRead::Busy;
    static const UINT exclude=RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    static const UINT history=RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if(IsClipboardFormatAvailable(exclude))return IslandClipboardRead::Excluded;
    const auto flag=GetClipboardData(history);const auto* included=flag&&GlobalSize(flag)>=sizeof(DWORD)?static_cast<const DWORD*>(GlobalLock(flag)):nullptr;
    if(included){const bool skip=*included==0;GlobalUnlock(flag);if(skip)return IslandClipboardRead::Excluded;}
    IslandClip clip;
    if(IsClipboardFormatAvailable(CF_HDROP)){
        const auto drop=static_cast<HDROP>(GetClipboardData(CF_HDROP));const auto count=drop?DragQueryFileW(drop,0xffffffff,nullptr,0):0;
        if(!count||count>200)return IslandClipboardRead::Unsupported;
        clip.kind=IslandClip::Kind::Files;
        for(UINT i=0;i<count;++i){
            const auto length=DragQueryFileW(drop,i,nullptr,0);if(!length||length>32760)return IslandClipboardRead::Unsupported;
            std::wstring path(length+1,L'\0');DragQueryFileW(drop,i,path.data(),length+1);path.resize(length);clip.files.push_back(std::move(path));
        }
        const auto handle=GetClipboardData(EffectFormat());const auto* effect=handle&&GlobalSize(handle)>=sizeof(DWORD)?static_cast<const DWORD*>(GlobalLock(handle)):nullptr;
        if(effect){clip.effect=(*effect&DROPEFFECT_MOVE)?DROPEFFECT_MOVE:DROPEFFECT_COPY;GlobalUnlock(handle);}
    }else{
        const std::pair<UINT,IslandClip::ImageType> formats[]{{PngFormat(),IslandClip::ImageType::Png},{CF_DIBV5,IslandClip::ImageType::DibV5},{CF_DIB,IslandClip::ImageType::Dib}};
        for(const auto& format:formats){
            if(!IsClipboardFormatAvailable(format.first))continue;
            clip.kind=IslandClip::Kind::Image;clip.imageType=format.second;clip.image=ClipboardBytes(format.first);
            if(!clip.image.empty()&&Thumbnail(clip)){SealImage(clip);break;}
            clip.image.clear();
        }
        if(clip.image.empty()){
            clip=IslandClip{};
            const auto handle=GetClipboardData(CF_UNICODETEXT);const auto count=handle?GlobalSize(handle)/sizeof(wchar_t):0;
            const auto* data=count?static_cast<const wchar_t*>(GlobalLock(handle)):nullptr;
            if(data){const auto limit=std::min(count,IslandTextLimit+1);const auto end=std::find(data,data+limit,L'\0');
                if(end!=data+limit)clip.text.assign(data,end);GlobalUnlock(handle);}
            if(clip.text.empty()||clip.text.find_first_not_of(L" \r\n\t")==std::wstring::npos)return IslandClipboardRead::Unsupported;
        }
    }
    output=std::move(clip);return IslandClipboardRead::Ready;
}
bool WriteIslandClipboard(HWND owner,const IslandClip& clip){
    std::vector<unsigned char> bytes,fallback;
    UINT format=CF_UNICODETEXT;
    if(clip.kind==IslandClip::Kind::Files){
        if(!FilePathsValid(clip.files)||std::any_of(clip.files.begin(),clip.files.end(),[](const auto& path){return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES;}))return false;
        std::size_t count=1;for(const auto& path:clip.files)count+=path.size()+1;
        bytes.resize(sizeof(DROPFILES)+count*sizeof(wchar_t));DROPFILES header{};header.pFiles=sizeof(header);header.fWide=TRUE;
        std::memcpy(bytes.data(),&header,sizeof(header));auto* dest=reinterpret_cast<wchar_t*>(bytes.data()+sizeof(header));
        for(const auto& path:clip.files){std::copy(path.begin(),path.end(),dest);dest+=path.size()+1;}format=CF_HDROP;
    }else if(clip.kind==IslandClip::Kind::Image){
        bytes=clip.ImageData();format=clip.imageType==IslandClip::ImageType::Png?PngFormat():clip.imageType==IslandClip::ImageType::DibV5?CF_DIBV5:CF_DIB;
        if(clip.imageType==IslandClip::ImageType::Png){fallback=PngDib(bytes);if(fallback.empty())return false;}
    }else{
        if(clip.text.empty()||clip.text.size()>IslandTextLimit)return false;
        bytes.resize((clip.text.size()+1)*sizeof(wchar_t));std::memcpy(bytes.data(),clip.text.data(),clip.text.size()*sizeof(wchar_t));
    }
    if(bytes.empty()||bytes.size()>MaxImage)return false;
    ClipboardLease lease;lease.open=OpenClipboard(owner)!=FALSE;if(!lease.open||!EmptyClipboard())return false;
    if(clip.kind==IslandClip::Kind::Files){
        if(!Data(EffectFormat(),&clip.effect,sizeof(clip.effect)))return false;
    }
    if(!Data(format,bytes.data(),bytes.size()))return false;
    if(!fallback.empty())Data(CF_DIBV5,fallback.data(),fallback.size());
    return true;
}
std::wstring IslandClipLabel(const IslandClip& clip,bool english){
    if(clip.kind==IslandClip::Kind::Text)return clip.text;
    if(clip.kind==IslandClip::Kind::Image)return (english?L"Image ":L"图片 ")+std::to_wstring(clip.imageWidth)+L" × "+std::to_wstring(clip.imageHeight);
    std::wstring names;
    for(const auto& path:clip.files){if(!names.empty())names+=L"、";names+=std::filesystem::path(path).filename().wstring();if(names.size()>160)break;}
    return (clip.effect==DROPEFFECT_MOVE?(english?L"Cut · ":L"剪切 · "):(english?L"Files · ":L"文件 · "))+names;
}

struct IslandToolsData::Storage {
    std::filesystem::path file;
    std::mutex mutex;std::condition_variable wake,idle;
    struct Snapshot {std::deque<std::shared_ptr<const IslandClip>> history;std::vector<std::wstring> files;};
    Snapshot pending;bool dirty=false,busy=false,stop=false;
    std::thread worker;
    std::shared_ptr<ImageFiles> images;
    explicit Storage(std::filesystem::path value):file(std::move(value)),images(std::make_shared<ImageFiles>(file.wstring()+L".images")){}
    // Valid history fits the queue after removed entries have been discarded.
    // Retain the embedded format if the bytes cannot enter the pending queue.
    void Externalize(IslandClip& clip){
        if(!images->Put(clip.id,clip.image))return;
        clip.image=std::vector<unsigned char>{};
        clip.loadImage=[files=images,id=clip.id]{return files->Get(id);};
    }
    static bool Stored(const IslandClip& clip){return clip.kind==IslandClip::Kind::Image&&clip.image.empty()&&clip.loadImage;}
    ~Storage(){if(worker.joinable()){{std::lock_guard<std::mutex> lock(mutex);stop=true;}wake.notify_one();worker.join();}}
    void Queue(Snapshot next,IslandClip* image){
        std::unordered_set<std::uint64_t> keep;
        for(const auto& clip:next.history)if(clip->kind==IslandClip::Kind::Image)keep.insert(clip->id);
        images->DiscardRemoved(keep);
        // The new entry is still private to the UI thread at this point.
        if(image)Externalize(*image);
        std::lock_guard<std::mutex> lock(mutex);pending=std::move(next);dirty=true;
        if(!worker.joinable())worker=std::thread([this]{Run();});wake.notify_one();
    }
    void Flush(){std::unique_lock<std::mutex> lock(mutex);idle.wait(lock,[this]{return !dirty&&!busy;});}
    void Run(){
        for(;;){Snapshot snapshot;
            {std::unique_lock<std::mutex> lock(mutex);wake.wait(lock,[this]{return stop||dirty;});if(!dirty&&stop)return;
             snapshot=pending;dirty=false;busy=true;}
            try{
                std::unordered_set<std::uint64_t> keep;for(const auto& clip:snapshot.history)if(Stored(*clip))keep.insert(clip->id);
                images->Collect(keep);
                for(const auto& clip:snapshot.history)if(Stored(*clip))images->Write(clip->id);
                Save(snapshot);
            }catch(...){}
            {std::lock_guard<std::mutex> lock(mutex);busy=false;}idle.notify_all();
        }
    }
    void Save(const Snapshot& snapshot){
        using json=nlohmann::json;json value={{"schema",1},{"history",json::array()},{"files",json::array()}};
        for(const auto& clip:snapshot.history){json row={{"id",clip->id},{"kind",static_cast<int>(clip->kind)},{"text",text::Utf8(clip->text)},
            {"effect",clip->effect},{"imageType",static_cast<int>(clip->imageType)},{"files",json::array()},{"image",json::binary(clip->image)}};
            if(Stored(*clip)&&clip->thumbnail){
                // The image itself is in its own file; keep what a restart needs to list it.
                const auto& thumb=*clip->thumbnail;const auto* pixels=reinterpret_cast<const std::uint8_t*>(thumb.pixels.data());
                row["imageBytes"]=clip->imageBytes;row["imageHash"]=clip->imageHash;row["imageWidth"]=clip->imageWidth;row["imageHeight"]=clip->imageHeight;
                row["thumbWidth"]=thumb.width;row["thumbHeight"]=thumb.height;row["thumb"]=json::binary(std::vector<std::uint8_t>(pixels,pixels+thumb.pixels.size()*4));
            }
            for(const auto& path:clip->files)row["files"].push_back(text::Utf8(path));value["history"].push_back(std::move(row));}
        for(const auto& path:snapshot.files)value["files"].push_back(text::Utf8(path));
        const auto bytes=json::to_cbor(value);if(bytes.size()>DiskLimit)return;
        WriteProtected(file,bytes.data(),bytes.size());
    }
    // Restores an entry whose image lives in its own file.
    bool Restore(const nlohmann::json& row,IslandClip& clip){
        if(!clip.id||!images->Has(clip.id))return false;
        clip.imageBytes=row.value("imageBytes",std::size_t(0));clip.imageHash=row.value("imageHash",std::uint64_t(0));
        clip.imageWidth=row.value("imageWidth",0u);clip.imageHeight=row.value("imageHeight",0u);
        const unsigned width=row.value("thumbWidth",0u),height=row.value("thumbHeight",0u);const auto thumb=row.find("thumb");
        if(!clip.imageBytes||clip.imageBytes>MaxImage||!clip.imageWidth||!clip.imageHeight||!width||!height||width>64||height>64||
           thumb==row.end()||!thumb->is_binary()||thumb->get_binary().size()!=static_cast<std::size_t>(width)*height*4)return false;
        auto bitmap=std::make_shared<WidgetBitmap>();bitmap->width=width;bitmap->height=height;bitmap->pixels.resize(static_cast<std::size_t>(width)*height);
        std::memcpy(bitmap->pixels.data(),thumb->get_binary().data(),bitmap->pixels.size()*4);
        clip.thumbnail=std::move(bitmap);clip.loadImage=[files=images,id=clip.id]{return files->Get(id);};return true;
    }
    void Load(IslandToolsData& tools){
        try{
            nlohmann::json value;
            if(!ReadProtected(file,DiskLimit,[&](const BYTE* data,std::size_t size){value=nlohmann::json::from_cbor(data,data+size);}))return;
            if(value.at("schema")!=1||!value.at("history").is_array()||!value.at("files").is_array())return;
            std::size_t budget=0;
            for(const auto& row:value["history"]){
                // Preferences are loaded by the session after this data model.
                // Keep the full supported history until that limit is applied.
                if(tools.history.size()>=IslandClipboardMaxLimit)break;
                IslandClip clip;const int kind=row.at("kind").get<int>();if(kind<0||kind>2)continue;clip.kind=static_cast<IslandClip::Kind>(kind);
                if(const auto id=row.find("id");id!=row.end()&&id->is_number_unsigned())clip.id=id->get<std::uint64_t>();
                clip.text=text::Wide(row.at("text").get<std::string>());if(clip.text.size()>IslandTextLimit)continue;
                clip.effect=row.value("effect",DWORD(DROPEFFECT_COPY));if(clip.effect!=DROPEFFECT_MOVE)clip.effect=DROPEFFECT_COPY;
                for(const auto& path:row.at("files")){if(clip.files.size()>=200)break;clip.files.push_back(text::Wide(path.get<std::string>()));}
                const int type=row.at("imageType").get<int>();if(type<0||type>2)continue;clip.imageType=static_cast<IslandClip::ImageType>(type);
                if(row.at("image").is_binary())clip.image=row.at("image").get_binary();
                if(clip.kind==IslandClip::Kind::Text&&clip.text.empty())continue;
                if(clip.kind==IslandClip::Kind::Files&&!FilePathsValid(clip.files))continue;
                if(clip.kind==IslandClip::Kind::Image&&(clip.image.empty()?!Restore(row,clip):clip.image.size()>MaxImage||!Thumbnail(clip)))continue;
                if(Weight(clip)>HistoryBudget-budget)break;budget+=Weight(clip);tools.history.push_back(std::make_shared<const IslandClip>(std::move(clip)));
            }
            for(const auto& path:value["files"]){if(tools.files.size()>=32)break;const auto wide=text::Wide(path.get<std::string>());
                if(!wide.empty()&&wide.size()<=32760&&GetFileAttributesW(wide.c_str())!=INVALID_FILE_ATTRIBUTES&&std::find(tools.files.begin(),tools.files.end(),wide)==tools.files.end())tools.files.push_back(wide);}
        }catch(...){tools.history.clear();tools.files.clear();}
    }
};
IslandToolsData::IslandToolsData(std::filesystem::path file){
    if(!file.empty()){storage_=std::make_unique<Storage>(std::move(file));storage_->Load(*this);}
    for(const auto& clip:history)if(clip->id>=nextClipId_)nextClipId_=clip->id+1;
    std::unordered_set<std::uint64_t> seen;bool migrated=false;
    for(auto& entry:history){
        if(entry->id&&seen.insert(entry->id).second)continue;
        auto clip=std::make_shared<IslandClip>(*entry);
        // A stored image is bound to its old ID; reload it so it moves along.
        if(Storage::Stored(*clip)){clip->image=clip->loadImage();clip->loadImage=nullptr;}
        clip->id=AllocateClipId();seen.insert(clip->id);entry=std::move(clip);migrated=true;
    }
    history.erase(std::remove_if(history.begin(),history.end(),[](const auto& clip){return clip->kind==IslandClip::Kind::Image&&clip->image.empty()&&!clip->loadImage;}),history.end());
    // Older files embed every image; move them out so they stop occupying RAM.
    if(storage_)for(auto& entry:history)if(entry->kind==IslandClip::Kind::Image&&!entry->image.empty()){
        auto clip=std::make_shared<IslandClip>(*entry);
        SealImage(*clip);
        storage_->Externalize(*clip);
        entry=std::move(clip);
        migrated=true;
    }
    if(migrated)Changed();
}
IslandToolsData::~IslandToolsData()=default;
std::uint64_t IslandToolsData::AllocateClipId(){
    for(;;){const auto id=nextClipId_++;if(id&&!FindClip(id))return id;}
}
bool IslandToolsData::TrimHistory(){
    std::size_t bytes=0,count=0;
    for(auto it=history.begin();it!=history.end();++it){
        bytes+=Weight(**it);
        if(bytes>HistoryBudget||count++>=clipboardLimit){history.erase(it,history.end());return true;}
    }
    return false;
}
void IslandToolsData::ApplyPreferences(bool clipboard,bool stash,std::size_t limit){
    clipboardEnabled=clipboard;stashEnabled=stash;clipboardLimit=std::clamp(limit,std::size_t(1),IslandClipboardMaxLimit);
    if(TrimHistory())Changed();
}
std::shared_ptr<const IslandClip> IslandToolsData::FindClip(std::uint64_t id) const {
    if(!id)return {};
    const auto it=std::find_if(history.begin(),history.end(),[id](const auto& clip){return clip->id==id;});
    return it==history.end()?nullptr:*it;
}
bool IslandToolsData::RemoveClip(std::uint64_t id){
    const auto it=std::find_if(history.begin(),history.end(),[id](const auto& clip){return id&&clip->id==id;});
    if(it==history.end())return false;
    history.erase(it);Changed();return true;
}
bool IslandToolsData::Remember(IslandClip clip){
    if(!clipboardEnabled)return false;
    SealImage(clip);
    if(!history.empty()&&history.front()->Same(clip))return false;
    const auto previous=std::find_if(history.begin(),history.end(),[&](const auto& item){return item->Same(clip);});
    clip.id=previous==history.end()?AllocateClipId():(*previous)->id;
    history.erase(std::remove_if(history.begin(),history.end(),[&](const auto& item){return item->Same(clip);}),history.end());
    auto entry=std::make_shared<IslandClip>(std::move(clip));
    history.push_front(entry);
    TrimHistory();
    const bool admitImage=!history.empty()&&history.front()==entry&&entry->kind==IslandClip::Kind::Image&&!entry->image.empty();
    Changed(admitImage?entry.get():nullptr);
    return true;
}
void IslandToolsData::Changed(){Changed(nullptr);}
void IslandToolsData::Changed(IslandClip* image){
    if(storage_)storage_->Queue({history,files},image);
    if(onChanged)onChanged();
}
void IslandToolsData::Flush(){if(storage_)storage_->Flush();}
}
