#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <zlib.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <list>
#include <mutex>
#include <numeric>
#include <thread>
#include <vector>

#include "../src/cache_space.h"
#include "../src/display_bitmap.h"
#include "../src/native_preview_cache.h"
#include "../src/playback_block.h"
#include "cel_scheduler.hpp"
#include "retas/numeric.hpp"
#include "retas/preview.hpp"
#include "retas/score_motion_check.hpp"

void limit_renderer_memory(unsigned mib);
namespace fs=std::filesystem;
using Hash=std::array<BYTE,32>;

static Hash fingerprint(std::span<const std::uint8_t> bytes){
    Hash result{};
    if(bytes.size()>MAXDWORD||!sha(bytes.data(),DWORD(bytes.size()),result.data()))
        throw std::runtime_error("Cannot hash renderer input");
    return result;
}
static Hash fingerprint_file(const fs::path& file){
    Hash result{};
    if(!file_digest(file.c_str(),result.data()))throw std::runtime_error("Cannot fingerprint project file");
    return result;
}
#include "disk_cache.hpp"
#include "../src/journal_digest.h"
#include "../src/motion_ipc.h"
struct RenderResult {size_t cached{},written{},fallback{},cel_hits{},cel_renders{};};
// Unsaved paint belongs to the live process. Keep recently composed previews
// compressed in memory so a second display scale never writes that paint to disk.
class LiveFrames {
    struct Entry {Hash key;std::vector<BYTE> packed;};
    std::list<Entry> entries_;
    size_t used_{},limit_;
public:
    explicit LiveFrames(size_t limit):limit_(limit){}
    bool read(const Hash& key,BYTE* pixels,size_t size){
        auto it=std::find_if(entries_.begin(),entries_.end(),[&](const auto& e){return e.key==key;});
        if(it==entries_.end())return false;
        uLongf length=uLongf(size);
        if(uncompress(pixels,&length,it->packed.data(),uLong(it->packed.size()))!=Z_OK||length!=size)return false;
        entries_.splice(entries_.begin(),entries_,it);return true;
    }
    void store(const Hash& key,const BYTE* pixels,size_t size){
        try{
            uLongf capacity=compressBound(uLong(size));
            std::vector<BYTE> packed(capacity);
            if(compress2(packed.data(),&capacity,pixels,uLong(size),1)!=Z_OK||capacity+sizeof(Entry)>limit_)return;
            // A large temporary from compressBound must not count as retained capacity.
            std::vector<BYTE> retained(packed.begin(),packed.begin()+capacity);
            const size_t charge=retained.capacity()+sizeof(Entry);
            while(!entries_.empty()&&used_+charge>limit_){used_-=entries_.back().packed.capacity()+sizeof(Entry);entries_.pop_back();}
            entries_.push_front({key,std::move(retained)});used_+=charge;
        }catch(const std::bad_alloc&){entries_.clear();used_=0;}
    }
};
using DirtyLoader=std::function<std::optional<retas::PreparedMotionCel>(const fs::path&)>;
// Use the same GDI halftone conversion as the player. A display-sized copy is
// optional; the canonical frame remains usable if GDI or the cache is full.
static bool scale_frame(const BYTE* source, int w, int h, BYTE* destination,
                        int dw, int dh) {
  HDC dc = GetDC(nullptr);
  if (!dc)
    return false;
  BITMAPINFO info;
  bitmap_info(&info, dw, dh);
  void* bits = nullptr;
  HBITMAP bitmap =
      CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  bool ready = bitmap && blit_pixels(dc, bitmap, dw, dh, source, w, h);
  if (ready) {
    GdiFlush();
    memcpy(destination, bits, size_t(dw) * dh * 4);
  }
  if (bitmap)
    DeleteObject(bitmap);
  ReleaseDC(nullptr, dc);
  return ready;
}
static void prepare_display(const fs::path& out, const fs::path& full,
                            const Hash& key, int w, int h, int dw, int dh,
                            DWORD disk_mib) {
  WCHAR name[72];
  if (!display_frame_name(key.data(), dw, dh, name))
    return;
  const auto path = out / name;
  std::error_code ec;
  if (fs::exists(path, ec) && cached_pixels(path, dw, dh, {}, disk_mib))
    return;
  std::vector<BYTE> pixels(size_t(w) * h * 4);
  if (!cached_pixels(full, w, h, pixels))
    return;
  if (scale_frame(pixels.data(), w, h, pixels.data(), dw, dh))
    store_pixels(out, path, dw, dh, {pixels.data(), size_t(dw) * dh * 4},
                 disk_mib);
}

struct DisplayFrame {
  int width, height;
  bool ready{};
  fs::path path;
};
static void require_frame_space(const fs::path& out, size_t bytes) {
  ULARGE_INTEGER free_space{};
  if (!GetDiskFreeSpaceExW(out.c_str(), &free_space, nullptr, nullptr) ||
      free_space.QuadPart < 128ULL * 1024 * 1024 + bytes)
    throw std::runtime_error("Insufficient frame cache space");
}

static void write_frame(const fs::path& out,const fs::path& path,const retas::Raster& image,
                        RenderPool& pool,BYTE* shared,bool persist,DWORD disk_mib){
    const auto bytes=size_t(image.width)*image.height*4;
    if(!shared)require_frame_space(out,bytes);
    std::vector<BYTE> pixels(bytes);
    pool.parallel((image.height+63)/64,[&](size_t band){
        for(int y=int(band)*64;y<std::min(image.height,int(band+1)*64);++y)for(int x=0;x<image.width;++x){
            auto p=image.pixel(x,y);auto* row=pixels.data()+(size_t(y)*image.width+x)*4;
            row[0]=BYTE(p.b>>8);row[1]=BYTE(p.g>>8);row[2]=BYTE(p.r>>8);row[3]=0;
        }
    });
    if(shared)memcpy(shared,pixels.data(),bytes);
    if(!persist)return;
    if(!store_pixels(out,path,image.width,image.height,pixels,disk_mib)&&!shared)
        throw std::runtime_error("Cannot publish frame within the disk budget");

}

// Adjacent exposures usually keep most of their drawings. Share immutable runs
// with the scheduler; eviction drops only the session's reference.
class PreparedDrawings {
  using Drawing = std::shared_ptr<const retas::PreparedMotionCel>;
  struct Entry {
    fs::path key;
    Drawing drawing;
    size_t bytes;
  };
  std::list<Entry> entries_;
  std::mutex mutex_;
  size_t used_{}, limit_;

 public:
  explicit PreparedDrawings(size_t limit) : limit_(limit) {}
  Drawing find(const fs::path& key) {
    std::lock_guard guard(mutex_);
    auto it = std::find_if(entries_.begin(), entries_.end(),
                           [&](const auto& e) { return e.key == key; });
    if (it == entries_.end())
      return {};
    entries_.splice(entries_.begin(), entries_, it);
    return entries_.front().drawing;
  }
  void keep(const fs::path& key, Drawing drawing) {
    const auto charge =
        sizeof(Entry) + sizeof(*drawing) +
        key.native().size() * sizeof(fs::path::value_type) +
        drawing->pixels.capacity() * sizeof(retas::PreviewPixel) +
        drawing->runs.capacity() * sizeof(retas::PreparedMotionCel::Run);
    if (charge > limit_)
      return;
    std::lock_guard guard(mutex_);
    while (!entries_.empty() &&
           (used_ + charge > limit_ || entries_.size() >= 256)) {
      used_ -= entries_.back().bytes;
      entries_.pop_back();
    }
    try {
      entries_.push_front({key, std::move(drawing), charge});
      used_ += charge;
    } catch (const std::bad_alloc&) {
      // The scheduler still owns the prepared drawing for this exposure.
    }
  }
  void clear() {
    std::lock_guard guard(mutex_);
    entries_.clear();
    used_ = 0;
  }
};

static RenderResult render_plan(retas::ScoreMotionCheckSession& plan,const fs::path& out,const CacheContext& ctx,
        const RenderSettings& config,RenderPool& pool,MotionRequest* status=nullptr,BYTE* shared=nullptr,
        const std::map<fs::path,Hash>* expected=nullptr,const DirtyLoader& dirty_loader={},LiveFrames* volatile_frames=nullptr,
        double display_scale=100, DisplayFrame* display=nullptr, PreparedDrawings* drawings=nullptr, bool keep_alpha=false){
    const auto frames=plan.unique_frames();const auto [w,h]=plan.unscaled_size();
    const auto& settings=plan.settings();Hash prefs{};
    if(!worker_settings_key(100,settings.background,settings.show_score_layer,settings.darken,settings.show_shadow_layer,
                            settings.show_all,w,h,prefs.data()))throw std::runtime_error("Cannot identify playback settings");
    if (keep_alpha) { // Domain-separate transparent editing layers from opaque playback frames.
        std::array<Hash,2> key{prefs,{}};key[1][0]=1;prefs=fingerprint({reinterpret_cast<const BYTE*>(key.data()),sizeof(key)});
    }
    const auto cel_options=drawing_settings(settings.show_all,settings.show_shadow_layer,w,h,ctx);
    const size_t limit=std::min(config.threads?unsigned(config.threads):std::min(4u,unsigned(render_cpus())),
                                std::max(1u,unsigned(config.memory_mib)/128));
    pool.set_limit(limit);
    std::vector<std::vector<fs::path>> ordered;
    std::vector<unsigned char> missing(frames.size());
    std::map<fs::path,std::optional<Hash>> ids;
    std::vector<fs::path> paths;
    for(size_t i=0;i<frames.size();++i){
        bool absent=false;ordered.push_back(plan.cel_paths(frames[i],&absent));missing[i]=absent;
        for(const auto& p:ordered.back())if(ids.try_emplace(p).second)paths.push_back(p);
    }
    if(status)InterlockedExchange(&status->total,LONG(frames.size()));
    pool.parallel(paths.size(),[&](size_t i){
        const auto& p=paths[i];
        if(expected){
            const auto it=expected->find(p);
            if(it!=expected->end()){ids.at(p)=it->second;return;}
        }
        if (fs::exists(p)) {
          HANDLE file = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
          Hash digest{};
          if (file == INVALID_HANDLE_VALUE) {
              digest = fingerprint_file(p);
          } else {
              BOOL ok = journal_digest(file, digest.data());
              CloseHandle(file);
              if (!ok) throw std::runtime_error("Cannot fingerprint drawing");
          }
          ids.at(p) = source_identity(p, digest);
          if (status && status->warm_native_previews)
            warm_source_preview(p, out, config.disk_mib);
        }
    });
    RenderResult result;std::mutex log;
    const auto mark=[&](size_t n,bool hit,bool fallback){
        std::lock_guard guard(log);
        if(hit)++result.cached;else if(fallback)++result.fallback;else ++result.written;
        if(status){if(hit)InterlockedIncrement(&status->cached);if(fallback)InterlockedIncrement(&status->fallback);
                   InterlockedIncrement(&status->completed);}
    };
    std::vector<Hash> keys(frames.size());std::vector<fs::path> outputs(frames.size());std::vector<unsigned char> needs(frames.size(),1);
    pool.parallel(frames.size(),[&](size_t n){
        std::vector<Hash> sources;bool absent=missing[n];
        for(const auto& p:ordered[n]){auto& id=ids.at(p);if(id)sources.push_back(*id);else absent=true;}
        if(sources.size()>MaxFrameInputs){needs[n]=0;mark(n,false,true);return;}
        keys[n]=composed_key(prefs,ctx,sources,absent,w,h);outputs[n]=frame_path(out,keys[n]);
        if(dirty_loader&&volatile_frames&&volatile_frames->read(keys[n],shared,size_t(w)*h*4)){needs[n]=0;mark(n,true,false);return;}
        if (display) {
            WCHAR name[72];
            if (display_frame_name(keys[n].data(),display->width,display->height,name)) {
                display->path=out/name;
                if (cached_pixels(display->path,display->width,display->height,
                                  {shared,size_t(display->width)*display->height*4})) {
                    display->ready=true;needs[n]=0;mark(n,true,false);return;
                }
            }
        }
        auto output = shared ? std::span<BYTE>(shared,size_t(w)*h*4) : std::span<BYTE>{};
        try{if(!dirty_loader&&cached_pixels(outputs[n],w,h,output,shared?0:config.disk_mib)){
            needs[n]=0;mark(n,true,false);
        }}catch(const std::bad_alloc&){/* Retry under the render memory policy. */}
    });
    const auto prepare=[&](const fs::path& p,std::optional<Hash>& id) -> std::shared_ptr<const retas::PreparedMotionCel> {
        id=ids.at(p);
        if(!id){auto cel=std::make_shared<retas::PreparedMotionCel>();cel->missing=true;return cel;}
        const auto path=drawing_path(out,*id,cel_options);
        if(dirty_loader)if(auto paint=dirty_loader(p)){if(status)InterlockedIncrement(&status->paints);return std::make_shared<retas::PreparedMotionCel>(std::move(*paint));}
        auto hit=drawings?drawings->find(path):nullptr;
        if(!hit) {
            if(auto cached=read_drawing(path,w,h)){
                hit=std::make_shared<retas::PreparedMotionCel>(std::move(*cached));
                if(drawings)drawings->keep(path,hit);
            }
        }
        if(hit){
            std::lock_guard guard(log);++result.cel_hits;if(status)InterlockedIncrement(&status->cel_hits);return hit;
        }
        auto cel=plan.prepare_cel(p,[&](const fs::path&,auto bytes){
            if(source_identity(p,fingerprint(bytes))!=*id)throw std::runtime_error("Drawing changed while preparing");
            if (expected && status && status->warm_native_previews)
              warm_native_preview(out.c_str(), bytes.data(), bytes.size(),
                                  config.disk_mib);
        });
        if(cel.missing)throw std::runtime_error("Drawing disappeared while preparing");
        try{save_drawing(out,path,cel,config.disk_mib);}catch(const std::bad_alloc&){}
        {std::lock_guard guard(log);++result.cel_renders;if(status)InterlockedIncrement(&status->cel_renders);}
        auto prepared=std::make_shared<retas::PreparedMotionCel>(std::move(cel));
        if(drawings)drawings->keep(path,prepared);
        return prepared;
    };
    std::vector<size_t> pending,retry;
    for(size_t n=0;n<frames.size();++n)if(needs[n])pending.push_back(n);
    retry.reserve(pending.size());
    size_t concurrency=limit,peak=std::min(limit,std::max(paths.size(),frames.size()));
    const auto render=[&](size_t n,const CelSchedule* schedule){
        std::vector<Hash> used;
        retas::ScoreMotionCheckSession::CelLookup lookup;
        if(schedule)lookup=[&](const fs::path& p)->const retas::PreparedMotionCel&{return schedule->lookup(p,used,MaxFrameInputs);};
        auto parallel=[&](size_t count,const auto& task){pool.parallel(count,task);};
        std::vector<Hash> wanted;
        for(auto& path:ordered[n])if(auto id=ids.at(path))wanted.push_back(*id);
        std::vector<const retas::PreparedMotionCel*> layers;
        bool direct=schedule && !missing[n] && wanted.size()==ordered[n].size() && settings.scale==100;
        if(direct){
            for(const auto& path:ordered[n]){
                const auto& cel=lookup(path);
                if(cel.missing){direct=false;used.clear();break;}
                layers.push_back(&cel);
            }
        }
        if(direct){
            if(used!=wanted)throw std::runtime_error("Exposure changed while rendering");
            std::vector<BYTE> scratch;
            if(!shared){require_frame_space(out,size_t(w)*h*4);scratch.resize(size_t(w)*h*4);}
            std::span<BYTE> pixels(shared?shared:scratch.data(),size_t(w)*h*4);
            retas::render_stylos_bgrx(w,h,settings,layers,pixels,parallel,keep_alpha);
            if(!dirty_loader&&!store_pixels(out,outputs[n],w,h,pixels,config.disk_mib)&&!shared)
                throw std::runtime_error("Cannot publish frame within the disk budget");
        }else{
            if(keep_alpha)throw std::invalid_argument("No transparent layer surface");
            auto image=plan.render_frame(frames[n],[&](const fs::path& p,auto bytes){used.push_back(source_identity(p,fingerprint(bytes)));},
                                         {},lookup,parallel);
            if(used!=wanted)throw std::runtime_error("Exposure changed while rendering");
            write_frame(out,outputs[n],image,pool,shared,!dirty_loader,config.disk_mib);
        }
        if(dirty_loader&&volatile_frames)volatile_frames->store(keys[n],shared,size_t(w)*h*4);
        mark(n,false,false);
    };
    const auto attempt=[&](size_t n,const CelSchedule* schedule){
        try{render(n,schedule);}
        catch(const std::bad_alloc&){if(drawings)drawings->clear();if(schedule){std::lock_guard guard(log);retry.push_back(n);return;}mark(n,false,true);}
        catch(const std::length_error&){mark(n,false,true);}
        catch(const retas::UnsupportedPreview&){mark(n,false,true);}
        catch(const std::invalid_argument&){mark(n,false,true);}
        catch(const retas::FormatError&){mark(n,false,true);}
    };
    while(!pending.empty()){
        std::optional<CelSchedule> schedule;
        try{schedule.emplace(plan,pending);}catch(const std::bad_alloc&){break;}
        auto workers=std::min(concurrency,std::max({pending.size(),schedule->cel_count(),size_t((h+255)/256)}));
        pool.set_limit(workers);peak=std::max(peak,workers);
        schedule->run(pool,prepare,[&](size_t j){attempt(pending[j],&*schedule);});
        pending.swap(retry);retry.clear();if(workers==1)break;
        concurrency=std::max<size_t>(1,workers/2);std::sort(pending.begin(),pending.end());
    }
    pool.set_limit(1);
    for(auto n:pending){if(dirty_loader)mark(n,false,true);else attempt(n,nullptr);}
    if(!shared&&display_scale>0&&display_scale<100){
        const auto dw=retas::legacy_rt_double_to_int(w*display_scale*.01);
        const auto dh=retas::legacy_rt_double_to_int(h*display_scale*.01);
        if(dw&&dh&&*dw>0&&*dh>0&&(*dw!=w||*dh!=h)){
            for(size_t i=0;i<outputs.size();++i){
                if(outputs[i].empty())continue;
                try{prepare_display(out,outputs[i],keys[i],w,h,*dw,*dh,config.disk_mib);}
                catch(const std::bad_alloc&){break;}
                catch(const std::runtime_error&){/* Playback can scale the canonical frame. */}
            }
        }
    }
    for(size_t i=0;i<frames.size();++i)if(!shared&&fs::exists(outputs[i]))std::cout<<"Frame "<<frames[i]<<" "<<outputs[i].filename().string()<<"\n";
    std::cerr<<"cache: finalHits="<<result.cached<<" composed="<<result.written<<" drawingHits="<<result.cel_hits
             <<" drawingsPrepared="<<result.cel_renders<<" native="<<result.fallback<<"\n";
    std::cout<<"Rendered "<<frames.size()-result.fallback<<" of "<<frames.size()<<" distinct exposures using "<<peak<<" threads\n";
    return result;
}

static CacheContext project_context(const fs::path& scene,
                                    const fs::path& prefs) {
  CacheContext ctx;
  auto meta = scene;
  meta.replace_extension(L".mn6");
  if (fs::exists(meta))
    ctx.meta = fingerprint_file(meta);
  const auto color = prefs / L"Data/AppColor/pref.pff",
             vec = prefs / L"Data/AppVecSetting/pref.pff";
  if (fs::exists(color))
    ctx.color = fingerprint_file(color);
  if (fs::exists(vec))
    ctx.vector = fingerprint_file(vec);
  return ctx;
}
static retas::MotionCheckSettings project_settings(const fs::path& prefs) {
  retas::MotionCheckSettings settings;
  const auto options = prefs / L"Data/MotionCheckDlg/pref.pff";
  if (fs::exists(options))
    settings = retas::load_stylos_motion_preferences(
        retas::decode_preference_archive(retas::read_file(options)));
  return settings;
}
static retas::ScoreWorkflow open_project(const fs::path& scene) {
  retas::CutFolderRootLoadSettings load;
  load.read_only = true;
  load.model_root = "C:\\ScoreCut";
  load.metadata_encoding.code_page = GetACP();
  auto project = retas::ScoreWorkflow::open(scene, load);
  if (!project.cut_folder())
    throw std::runtime_error(project.association_error());
  return project;
}
static void saved(const fs::path& scene, const fs::path& out,
                  const fs::path& prefs, const RenderSettings& config,
                  RenderPool& pool, MotionRequest* status) {
  const auto scene_hash = fingerprint_file(scene);
  const auto ctx = project_context(scene, prefs);
  auto settings = project_settings(prefs);
  const double display_scale = settings.scale;
  settings.scale = 100;
  auto project = open_project(scene);
  retas::ScoreMotionCheckSession plan(
      project.document(), *project.cut_folder(), settings, {},
      retas::default_batch_image_codecs(), {}, {},
      retas::ScoreMotionRenderer::Stylos260);
  project.close();
  if (fingerprint_file(scene) != scene_hash)
    throw std::runtime_error("Sheet changed while opening");
  fs::create_directories(out);
  render_plan(plan, out, ctx, config, pool, status, nullptr, nullptr, {},
              nullptr, display_scale);
}

struct View {
    HANDLE handle{};
    void* ptr{};
    View(const wchar_t* name,DWORD access,size_t bytes){
        handle=OpenFileMappingW(access,FALSE,name);
        if(handle)ptr=MapViewOfFile(handle,access,0,0,bytes);
    }
    ~View(){if(ptr)UnmapViewOfFile(ptr);if(handle)CloseHandle(handle);}
};
static bool prepare_one_cel(const fs::path& path, const fs::path& out,
                            const fs::path& prefs,
                            const RenderSettings& config, WCHAR published[MAX_PATH]) {
  const auto source = retas::read_file(path);
  const auto id = source_identity(path, fingerprint(source));
  const auto page = retas::decode_cel_base(source);
  const int width = page.width(), height = page.height();
  retas::MotionCheckSettings settings;
  settings.show_all = 1;
  settings.scale = 100;
  CacheContext context;
  const auto color = prefs / L"Data/AppColor/pref.pff",
             vector = prefs / L"Data/AppVecSetting/pref.pff";
  if (fs::exists(color))
    context.color = fingerprint_file(color);
  if (fs::exists(vector))
    context.vector = fingerprint_file(vector);
  const auto output =
      drawing_path(out, id,
                   drawing_settings(true, settings.show_shadow_layer, width,
                                    height, context));
  warm_native_preview(out.c_str(), source.data(), source.size(),
                      config.disk_mib);
  if(output.native().size()>=MAX_PATH)return false;
  wcscpy(published,output.c_str());
  if (read_drawing(output, width, height))
    return true;
  retas::ScoreMotionCheckSession plan(width, height, settings, {path}, false);
  auto cel = plan.prepare_cel(path, [&](const fs::path&, auto bytes) {
    if (source_identity(path, fingerprint(bytes)) != id)
      throw std::runtime_error("Drawing changed during preparation");
  });
  if (cel.missing)
    return false;
  return save_drawing(out, output, cel, config.disk_mib);
}
static bool service(DWORD parent,DWORD session,RenderPool& pool,const RenderSettings& config){
    wchar_t name[100];ipc_name(name,parent,session,L"ctl");View ctl(name,FILE_MAP_ALL_ACCESS,sizeof(MotionRequest));
    if(!ctl.ptr)return false;
    auto& r=*static_cast<MotionRequest*>(ctl.ptr);
    ipc_name(name,parent,session,L"go");HANDLE go=OpenEventW(SYNCHRONIZE,FALSE,name);
    ipc_name(name,parent,session,L"done");HANDLE done=OpenEventW(EVENT_MODIFY_STATE,FALSE,name);
    if(!go||!done)return false;
    LiveFrames volatile_frames(std::min<size_t>(128ull<<20,(size_t(config.memory_mib)<<20)/8));
    while(WaitForSingleObject(go,INFINITE)==WAIT_OBJECT_0){
        r.success=0;
        try{
            if(r.version!=MotionIpcVersion||!wmemchr(r.cache,0,MAX_PATH))throw std::runtime_error("IPC version or path");
            if (r.command == MotionOneCel) {
              if (!wmemchr(r.sheet, 0, MAX_PATH) ||
                  !wmemchr(r.preferences, 0, MAX_PATH))
                throw std::runtime_error("Invalid cel source");
              r.success =
                  prepare_one_cel(r.sheet, r.cache, r.preferences, config, r.sources[0]);
            } else if (r.command == MotionSaved) {
              if (!wmemchr(r.sheet, 0, MAX_PATH) ||
                  !wmemchr(r.preferences, 0, MAX_PATH))
                throw std::runtime_error("Invalid sheet path");
              saved(r.sheet, r.cache, r.preferences, config, pool, &r);
              r.success = 1;
            } else if (r.command == MotionLive && r.width && r.height &&
                       r.width <= 20000 && r.height <= 20000 &&
                       uint64_t(r.width) * r.height <= 64ull * 1024 * 1024 &&
                       r.count <= MotionMaxSources) {
              const size_t bytes = size_t(r.width) * r.height * 4;
              surface_name(name, parent, session, r.snapshot);
              View output(name, FILE_MAP_WRITE, bytes);
              if (!output.ptr)
                throw std::runtime_error("Cannot map foreground surface");
              std::vector<fs::path> paths;
              std::map<fs::path, Hash> expected;
              std::map<fs::path, DWORD> paints;
              for (DWORD i = 0; i < r.count; ++i) {
                if (!wmemchr(r.sources[i], 0, MAX_PATH))
                  throw std::runtime_error("Invalid drawing path");
                paths.emplace_back(r.sources[i]);
                expected[paths.back()] = std::to_array(r.digests[i]);
                if (r.dirty[i])
                  paints.try_emplace(paths.back(), i);
              }
              retas::MotionCheckSettings settings;
              settings.scale = 100;
              settings.background = r.background;
              settings.darken = r.darken;
              settings.show_all = r.show_all;
              settings.show_shadow_layer = r.shadow;
              settings.show_score_layer = WORD(r.bank);
              retas::ScoreMotionCheckSession plan(r.width, r.height, settings,
                                                  std::move(paths),
                                                  r.missing != 0);
              CacheContext ctx{std::to_array(r.context[0]),
                               std::to_array(r.context[1]),
                               std::to_array(r.context[2])};
              DirtyLoader loader;
              if (!paints.empty())
                loader = [&](const fs::path& path)
                    -> std::optional<retas::PreparedMotionCel> {
                  auto it = paints.find(path);
                  if (it == paints.end())
                    return {};
                  wchar_t leaf[100];
                  dirty_name(leaf, parent, r.snapshot, it->second);
                  View source(leaf, FILE_MAP_READ, bytes);
                  if (!source.ptr)
                    throw std::runtime_error("Live drawing unavailable");
                  const auto* pixels =
                      static_cast<const retas::PreviewPixel*>(source.ptr);
                  retas::PreparedMotionCel cel;
                  for (DWORD y = 0; y < r.height; ++y) {
                    const auto* row = pixels + size_t(y) * r.width;
                    for (DWORD x = 0; x < r.width;) {
                      while (x < r.width && !row[x].a)
                        ++x;
                      const DWORD left = x;
                      while (x < r.width && row[x].a)
                        ++x;
                      if (x > left) {
                        auto begin = cel.pixels.size();
                        cel.pixels.insert(cel.pixels.end(), row + left,
                                          row + x);
                        cel.runs.push_back(
                            {int(left), int(y), begin, cel.pixels.size()});
                      }
                    }
                  }
                  return cel;
                };
              auto result = render_plan(plan, r.cache, ctx, config, pool, &r,
                                        static_cast<BYTE*>(output.ptr),
                                        &expected, loader, &volatile_frames);
              r.success = result.fallback == 0;
            }
        }catch(const std::exception& e){std::cerr<<e.what()<<"\n";}
        SetEvent(done);
    }
    CloseHandle(go);CloseHandle(done);return true;
}
#include "preview_session.hpp"  // NOLINT(build/include_subdir)
int wmain(int argc,wchar_t** argv){
    try{
        if (argc == 5 && !wcscmp(argv[1], L"--preview"))
          return motion_preview::preview_session(
              std::stoul(argv[2]), std::stoul(argv[3]), std::stoul(argv[4]));
        const bool serve=(argc==4 || argc==7) && !wcscmp(argv[1],L"--serve");
        auto config=render_settings();
        if(serve && argc==7){
            config.threads=std::stoul(argv[4]);
            config.memory_mib=std::stoul(argv[5]);
            config.disk_mib=std::stoul(argv[6]);
            if(!config.threads || !valid_render_settings(&config))return 2;
        }
        limit_renderer_memory(config.memory_mib);
        const auto count=std::min(config.threads?unsigned(config.threads):std::min(4u,unsigned(render_cpus())),std::max(1u,unsigned(config.memory_mib)/128u));
        RenderPool pool(count);
        if(serve||argc==5){
            DWORD id=std::stoul(argv[serve?2:4]);HANDLE parent=OpenProcess(SYNCHRONIZE,FALSE,id);if(!parent)return 2;
            std::thread([parent]{if(WaitForSingleObject(parent,INFINITE)==WAIT_OBJECT_0)ExitProcess(0);CloseHandle(parent);}).detach();
        }
        if(serve)return service(std::stoul(argv[2]),std::stoul(argv[3]),pool,config)?0:2;
        if(argc!=4&&argc!=5)return 2;
        saved(fs::absolute(argv[1]),argv[2],argv[3],config,pool,nullptr);return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
