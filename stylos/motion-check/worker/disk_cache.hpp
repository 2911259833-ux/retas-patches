#pragma once
#include <cstring>
#include <optional>

struct CacheContext {
    Hash meta{},color{},vector{};
    std::array<Hash,3> slots()const{return {meta,color,vector};}
};
static fs::path frame_path(const fs::path& dir,const Hash& key){
    wchar_t leaf[72];worker_frame_name(key.data(),leaf);return dir/leaf;
}
static Hash composed_key(const Hash& settings,const CacheContext& context,const std::vector<Hash>& ordered,
                         bool missing,int width,int height){
    Hash key{};auto slots=context.slots();
    if(!exposure_key(settings.data(),reinterpret_cast<const BYTE(*)[32]>(slots.data()),
        reinterpret_cast<const BYTE(*)[32]>(ordered.data()),DWORD(ordered.size()),missing,width,height,key.data()))
        throw std::length_error("Cannot identify exposure");
    return key;
}
static Hash source_identity(const fs::path& path,const Hash& digest){
    Hash id{};if(!motion_source_key(path.c_str(),digest.data(),id.data()))throw std::runtime_error("Cannot identify drawing");
    return id;
}
static fs::path drawing_path(const fs::path& dir,const Hash& source,const Hash& settings){
    std::array<Hash,2> parts{source,settings};Hash key{};
    if(!sha(parts.data(),sizeof(parts),key.data()))throw std::runtime_error("Cannot identify prepared drawing");
    wchar_t name[72];worker_frame_name(key.data(),name);name[0]=L'c';wcscpy(name+66,L".cel");return dir/name;
}
static Hash drawing_settings(bool show_all,bool shadow,int w,int h,const CacheContext& ctx){
    struct {DWORD version,all,shadow,w,h;Hash color,vector;} fields{1,show_all,shadow,DWORD(w),DWORD(h),ctx.color,ctx.vector};
    return fingerprint({reinterpret_cast<const BYTE*>(&fields),sizeof(fields)});
}

struct CacheInput {
    HANDLE handle;
    LARGE_INTEGER size{};
    explicit CacheInput(const fs::path& path):handle(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr)){
        if(handle!=INVALID_HANDLE_VALUE)GetFileSizeEx(handle,&size);
    }
    void close(){if(handle!=INVALID_HANDLE_VALUE){CloseHandle(handle);handle=INVALID_HANDLE_VALUE;}}
    ~CacheInput(){close();}
    bool read(void* dest,DWORD count){
        DWORD got=0;return handle!=INVALID_HANDLE_VALUE&&ReadFile(handle,dest,count,&got,nullptr)&&got==count;
    }
};
// A prerender cache hit can skip opening the layer archive altogether. Read
// just the embedded preview so an existing exposure or prepared drawing can
// still warm the shared native-preview pool.
static void warm_source_preview(const fs::path& path, const fs::path& dir,
                                DWORD disk_mib) {
  CacheInput file(path);
  BYTE prefix[10];
  if (!file.read(prefix, sizeof prefix) ||
      (memcmp(prefix, "CDGA", 4) && memcmp(prefix, "CCEL", 4)))
    return;
  DWORD n;
  memcpy(&n, prefix + 6, 4);
  n = _byteswap_ulong(n);
  if (n < 6 || n > MaxNativePreview - 4 || file.size.QuadPart < 10LL + n)
    return;
  try {
    std::vector<BYTE> source(10 + n);
    memcpy(source.data(), prefix, 10);
    if (file.read(source.data() + 10, n))
      warm_native_preview(dir.c_str(), source.data(), source.size(), disk_mib);
  } catch (const std::bad_alloc&) { /* optional warming must not interrupt
                                       playback */
  }
}
static bool store_pixels(const fs::path& dir,const fs::path& path,int w,int h,
                         std::span<const BYTE> pixels,DWORD disk_mib){
    if(pixels.empty() || pixels.size()>LZ4_MAX_INPUT_SIZE)return false;
    const int capacity=LZ4_compressBound(static_cast<int>(pixels.size()));
    Header header{FrameLz4,DWORD(w),DWORD(h),0,{}};
    std::vector<BYTE> packed(capacity);
    return encode_playback_block(&header,pixels.data(),DWORD(pixels.size()),packed.data(),capacity) &&
           store_cache_file(dir.c_str(),path.c_str(),&header,sizeof(header),packed.data(),header.size,disk_mib);
}
static bool cached_pixels(const fs::path& path,int w,int h,std::span<BYTE> output={},DWORD upgrade_mib=0){
    CacheInput file(path);Header header{};
    const auto size=size_t(w)*h*4;
    if(!file.read(&header,sizeof(header)) || header.w!=DWORD(w) || header.h!=DWORD(h) ||
       !size || size>LZ4_MAX_INPUT_SIZE || !header.size || file.size.QuadPart!=sizeof(header)+header.size)return false;
    if(header.magic==FrameLz4){
        if(!playback_block_size(DWORD(size),header.size))return false;
    }else if(header.magic!=FrameZlib || header.size>compressBound(uLong(size)))return false;
    std::vector<BYTE> scratch;
    if(output.empty()){scratch.resize(size);output=scratch;}
    if(output.size()!=size)return false;
    std::vector<BYTE> packed(header.size);
    if(!file.read(packed.data(),header.size))return false;
    if(header.magic==FrameLz4){
        if(!decode_playback_block(&header,packed.data(),output.data(),DWORD(size)))return false;
    }else{
        uLongf length=uLongf(size);
        if(uncompress(output.data(),&length,packed.data(),header.size)!=Z_OK || length!=size ||
           fingerprint(output)!=std::to_array(header.digest))return false;
        if(upgrade_mib){
            file.close();
            try{store_pixels(path.parent_path(),path,w,h,output,upgrade_mib);}
            catch(const std::bad_alloc&){/* The verified legacy frame is still usable. */}
        }
    }
    return true;
}
struct DrawingHeader {DWORD magic,runs,pixels,packed;Hash checksum;};
struct DiskRun {DWORD x,y,length;};
static_assert(sizeof(DiskRun)==12&&sizeof(retas::PreviewPixel)==4&&sizeof(DrawingHeader)==48);
static constexpr size_t max_drawing_bytes=512ull<<20;
static std::optional<retas::PreparedMotionCel> read_drawing(const fs::path& path,int w,int h){
    CacheInput file(path);DrawingHeader hdr{};
    if(!file.read(&hdr,sizeof(hdr))||hdr.magic!=0x314c4543||hdr.runs>hdr.pixels||
       hdr.pixels>size_t(w)*h)return {};
    const auto size=size_t(hdr.runs)*sizeof(DiskRun)+size_t(hdr.pixels)*4;
    if(size>max_drawing_bytes||!hdr.packed||hdr.packed>compressBound(uLong(size))||
       file.size.QuadPart!=sizeof(hdr)+hdr.packed)return {};
    std::vector<BYTE> packed(hdr.packed),raw(std::max<size_t>(1,size));uLongf length=uLongf(raw.size());
    if(!file.read(packed.data(),hdr.packed)||uncompress(raw.data(),&length,packed.data(),hdr.packed)!=Z_OK||
       length!=size||fingerprint({raw.data(),size})!=hdr.checksum)return {};
    retas::PreparedMotionCel cel;cel.runs.reserve(hdr.runs);
    size_t start=0;
    for(size_t i=0;i<hdr.runs;++i){
        DiskRun r;std::memcpy(&r,raw.data()+i*sizeof(r),sizeof(r));
        if(r.x>=DWORD(w)||r.y>=DWORD(h)||!r.length||r.length>DWORD(w)-r.x||r.length>hdr.pixels-start)return {};
        if(!cel.runs.empty()){
            const auto& prev=cel.runs.back();
            if(int(r.y)<prev.y||(int(r.y)==prev.y&&r.x<size_t(prev.x)+prev.end-prev.begin))return {};
        }
        cel.runs.push_back({int(r.x),int(r.y),start,start+r.length});start+=r.length;
    }
    if(start!=hdr.pixels)return {};
    cel.pixels.resize(start);if(start)std::memcpy(cel.pixels.data(),raw.data()+size_t(hdr.runs)*sizeof(DiskRun),start*4);
    return cel;
}
static bool save_drawing(const fs::path& dir,const fs::path& path,const retas::PreparedMotionCel& cel,DWORD disk_mib){
    const size_t size=cel.runs.size()*sizeof(DiskRun)+cel.pixels.size()*4;
    if(size>max_drawing_bytes||cel.missing)return false;
    std::vector<BYTE> raw(std::max<size_t>(1,size));size_t pos=0;
    for(const auto& run:cel.runs){
        DiskRun r{DWORD(run.x),DWORD(run.y),DWORD(run.end-run.begin)};
        std::memcpy(raw.data()+pos,&r,sizeof(r));pos+=sizeof(r);
    }
    if(!cel.pixels.empty())std::memcpy(raw.data()+pos,cel.pixels.data(),cel.pixels.size()*4);
    uLongf bound=compressBound(uLong(size));std::vector<BYTE> packed(bound);
    if(compress2(packed.data(),&bound,raw.data(),uLong(size),1)!=Z_OK)return false;
    DrawingHeader hdr{0x314c4543,DWORD(cel.runs.size()),DWORD(cel.pixels.size()),DWORD(bound),fingerprint({raw.data(),size})};
    return store_cache_file(dir.c_str(),path.c_str(),&hdr,sizeof(hdr),packed.data(),hdr.packed,disk_mib);
}
