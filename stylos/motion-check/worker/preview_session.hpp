#pragma once
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../../exposure-cache/preview_ipc.h"

namespace motion_preview {
struct Handle {
  HANDLE value{};
  ~Handle() {
    if (value)
      CloseHandle(value);
  }
};

struct VideoWriter {
  HMODULE library{};
  void* encoder{};
  using Open = void* (*)(const char*, int, int, int);
  using Write = int (*)(void*, const BYTE*);
  using Finish = int (*)(void*);
  using Close = void (*)(void*);
  Write write{};
  Finish finish{};
  Finish repeat{};
  Close close{};
  void open(const fs::path& dll, const fs::path& path, int width, int height,
            int fps) {
    library = LoadLibraryExW(
        dll.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
      throw std::runtime_error(
          "Cannot load StylosVideoEncoder.dll or FFmpeg DLLs");
    auto create = reinterpret_cast<Open>(GetProcAddress(library, "video_open"));
    write = reinterpret_cast<decltype(write)>(
        GetProcAddress(library, "video_write"));
    finish = reinterpret_cast<decltype(finish)>(
        GetProcAddress(library, "video_finish"));
    repeat = reinterpret_cast<Finish>(GetProcAddress(library, "video_repeat"));
    close = reinterpret_cast<decltype(close)>(
        GetProcAddress(library, "video_close"));
    if (!create || !write || !finish || !close ||
        !(encoder =
              create(reinterpret_cast<const char*>(path.u8string().c_str()),
                     width, height, fps)))
      throw std::runtime_error("Cannot initialize video encoder or output");
  }
  ~VideoWriter() {
    if (encoder)
      close(encoder);
    if (library)
      FreeLibrary(library);
  }
};

using PreviewPlan = retas::ScoreMotionCheckSession;
static std::unique_ptr<PreviewPlan> make_preview_plan(
    const retas::ScoreDocument& doc, const retas::CutFolderRoot& root,
    retas::MotionCheckSettings settings) {
  return std::make_unique<PreviewPlan>(
      doc, root, settings, retas::ScoreMotionRange{},
      retas::default_batch_image_codecs(), retas::ScoreMotionAudio{},
      std::stop_token{}, retas::ScoreMotionRenderer::Stylos260);
}

static int preview_session(DWORD parent, DWORD serial, DWORD exporting) {
  WCHAR name[96];
  preview_object(name, parent, serial, exporting, L"ctl");
  View control(name, FILE_MAP_ALL_ACCESS, sizeof(PreviewControl));
  if (!control.ptr)
    return 2;
  auto& r = *static_cast<PreviewControl*>(control.ptr);
  if (r.version != PreviewVersion || r.exporting != exporting ||
      !wmemchr(r.sheet, 0, MAX_PATH))
    return 2;
  try {
    HANDLE owner = OpenProcess(SYNCHRONIZE, FALSE, parent);
    if (!owner)
      return 2;
    std::thread([owner] {
      WaitForSingleObject(owner, INFINITE);
      ExitProcess(0);
    }).detach();
    preview_object(name, parent, serial, exporting, L"go");
    Handle go{OpenEventW(SYNCHRONIZE, FALSE, name)};
    if (!go.value)
      return 2;
    WCHAR roaming[MAX_PATH];
    DWORD length = GetEnvironmentVariableW(L"APPDATA", roaming, MAX_PATH);
    if (!length || length >= MAX_PATH)
      throw std::runtime_error("APPDATA unavailable");
    const auto prefs =
        fs::path(roaming) / L"CELSYS/RETAS STUDIO/Stylos/2.0/Preference";
    auto settings = project_settings(prefs);
    settings.scale = 100;
    const auto context = project_context(r.sheet, prefs);
    auto project = open_project(r.sheet);
    auto& doc = project.document();
    const auto& sheet = doc.data();
    r.layers = sheet.general.layer_count;
    r.frames = sheet.general.frame_count;
    r.fps = sheet.general.fps;
    if (r.layers < 1 || r.layers > PreviewLayers || r.frames < 1 || r.fps < 1)
      throw std::runtime_error("Invalid exposure sheet dimensions");
    for (int bank = 0; bank < 2; ++bank) {
      const auto& rows = bank ? sheet.derived_layers : sheet.primary_layers;
      for (int layer = 0; layer < r.layers; ++layer) {
        const int i = bank * r.layers + layer;
        const auto& label = rows.at(layer).name;
        const auto end = std::find(label.begin(), label.end(), 0);
        if (end != label.begin()) {
          const char* raw = reinterpret_cast<const char*>(label.data());
          int count = static_cast<int>(end - label.begin());
          int length = MultiByteToWideChar(GetACP(), 0, raw, count, nullptr, 0);
          std::wstring name(length, L'\0');
          if (!length || !MultiByteToWideChar(GetACP(), 0, raw, count,
                                              name.data(), length))
            throw std::runtime_error("Invalid exposure layer name");
          lstrcpynW(r.labels[i], name.c_str(), ARRAYSIZE(r.labels[i]));
        }
        r.enabled[i] =
            settings.show_score_layer == bank + 1 && rows[layer].field != 0;
      }
    }
    InterlockedExchange(&r.state, PreviewReady);
    if (WaitForSingleObject(go.value, INFINITE) != WAIT_OBJECT_0)
      return 2;
    preview_object(name, parent, serial, exporting, L"editing");
    View edit_view(name, FILE_MAP_ALL_ACCESS, sizeof(TimelinePreview));
    auto* edit = static_cast<TimelinePreview*>(edit_view.ptr);
    auto config = render_settings();
    if (exporting || (edit && r.memory_mib)) {
      config.threads = r.threads;
      config.memory_mib = r.memory_mib;
      config.disk_mib = r.disk_mib;
      if (!wmemchr(r.directory, 0, MAX_PATH))
        return 2;
      wcscpy(config.directory, r.directory);
    }
    WCHAR cache[MAX_PATH];
    if (!valid_render_settings(&config) || !ensure_render_cache(&config, cache))
      throw std::runtime_error("Cannot open exposure cache");
    limit_renderer_memory(config.memory_mib);
    RenderPool pool(
        std::max(1u, std::min(config.threads ? unsigned(config.threads) : 4u,
                              unsigned(config.memory_mib) / 128)));
    std::array<std::unique_ptr<PreviewPlan>, 2> banks;
    std::unique_ptr<PreviewPlan> full;
    int column_index[2][PreviewLayers]{};
    if (edit)
      settings.show_all = 1;
    if (exporting) {
      full = make_preview_plan(doc, *project.cut_folder(), settings);
      const auto size = full->unscaled_size();
      r.width = size[0];
      r.height = size[1];
    } else {
      // Enable every column only in our private copy, including columns
      // initially hidden in Stylos.
      auto copy = sheet;
      for (int bank = 0; bank < 2; ++bank) {
        auto& rows = bank ? copy.derived_layers : copy.primary_layers;
        int compact = 0;
        for (int i = 0; i < r.layers; ++i) {
          rows[i].field = !edit || (bank == edit->bank && edit->included[i]);
          column_index[bank][i] = rows[i].field ? compact++ : -1;
        }
      }
      retas::ScoreDocument all(std::move(copy));
      for (int b = 0; b < 2; ++b) {
        if (edit && b != edit->bank)
          continue;
        auto visual = settings;
        visual.show_score_layer = WORD(b + 1);
        banks[b] = make_preview_plan(all, *project.cut_folder(), visual);
        const auto size = banks[b]->unscaled_size();
        r.width = std::max<int>(r.width, size[0]);
        r.height = std::max<int>(r.height, size[1]);
      }
    }
    project.close();
    const size_t bytes = size_t(r.width) * r.height * 4;
    if (bytes > 256ull * 1024 * 1024)
      throw std::runtime_error("Preview surface too large");
    std::vector<BYTE> encoder_pixels;
    BYTE* pixels;
    Handle mapping;
    struct Surface {
      void* bits{};
      ~Surface() {
        if (bits)
          UnmapViewOfFile(bits);
      }
    } surface;
    VideoWriter video;
    if (exporting) {
      if (!wmemchr(r.temporary, 0, MAX_PATH) ||
          !wmemchr(r.encoder, 0, MAX_PATH))
        return 2;
      encoder_pixels.resize(bytes + 64);
      pixels = encoder_pixels.data();
      video.open(r.encoder, r.temporary, r.width, r.height, r.fps);
    } else {
      preview_object(name, parent, serial, 0, L"pixels");
      mapping.value = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                                         PAGE_READWRITE, 0, DWORD(bytes), name);
      if (!mapping.value || !(surface.bits = MapViewOfFile(
                                  mapping.value, FILE_MAP_WRITE, 0, 0, bytes)))
        throw std::runtime_error("Cannot map preview pixels");
      pixels = static_cast<BYTE*>(surface.bits);
    }
    preview_object(name, parent, serial, exporting, L"viewport");
    View view(name, FILE_MAP_ALL_ACCESS, sizeof(PreviewViewport));
    auto* viewport =
        exporting ? nullptr : static_cast<PreviewViewport*>(view.ptr);
    int last_width = 0, last_height = 0;
    PreparedDrawings drawings(
        std::min<size_t>(128ull << 20, (size_t(config.memory_mib) << 20) / 8));
    std::vector<fs::path> previous;
    int previous_bank = -1;
    bool previous_missing = false;
    preview_object(name, parent, serial, exporting, L"onions");
    View skins_view(name, FILE_MAP_READ, sizeof(TimelineSkins));
    auto* skins = static_cast<const TimelineSkins*>(skins_view.ptr);
    Handle published[3];
    for (int n = 0;; ++n) {
      LONG request = InterlockedCompareExchange(&r.request, 0, 0);
      int frame = exporting ? n : r.frame;
      if (frame < 0 || frame >= r.frames)
        return 2;
      std::vector<fs::path> paths;
      bool missing = false;
      auto visual = settings;
      if (full) {
        paths = full->cel_paths(frame, &missing);
      } else {
        bool selected[2]{};
        for (int l = r.layers - 1; l >= 0; --l)
          for (int b = 0; b < 2; ++b) {
            if (!r.selected[b * r.layers + l])
              continue;
            selected[b] = true;
            if (!banks[b] || column_index[b][l] < 0)
              continue;
            auto p = banks[b]->column_path(frame, column_index[b][l]);
            if (p && p->empty())
              missing = true;
            else if (p)
              paths.push_back(*p);
          }
        visual.show_score_layer = selected[0] ? (selected[1] ? 3 : 1) : 2;
      }
      int dw = r.width, dh = r.height;
      if (viewport && viewport->client_width > 0 &&
          viewport->client_height > 0) {
        dw = std::min<int>(r.width, viewport->client_width);
        dh = std::max(1, MulDiv(dw, r.height, r.width));
        if (dh > viewport->client_height) {
          dh = viewport->client_height;
          dw = std::max(1, MulDiv(dh, r.width, r.height));
        }
      }
      bool changed = dw != last_width || dh != last_height ||
                     paths != previous || missing != previous_missing ||
                     previous_bank != visual.show_score_layer;
      if (edit && edit->interactive) {
        edit->groups = edit->failed = 0;
        try {
          int bank = edit->bank;
          if (bank < 0 || bank > 1 || edit->split < 0 ||
              edit->split >= r.layers)
            throw std::invalid_argument("Invalid editing track");
          visual.show_score_layer = WORD(bank + 1);
          visual.background = 0xffffff;
          for (unsigned side = 0; side < 2; ++side) {
            std::vector<fs::path> group;
            for (int l = r.layers - 1; l >= 0; --l) {
              if (!r.selected[bank * r.layers + l] || l == edit->split ||
                  unsigned(l > edit->split) != side)
                continue;
              auto path =
                  banks[bank]->column_path(frame, column_index[bank][l]);
              if (path && !path->empty())
                group.push_back(*path);
            }
            if (group.empty())
              continue;
            timeline_surface_name(name, parent, serial, request, side);
            if (published[side].value)
              CloseHandle(published[side].value);
            published[side].value =
                CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                                   PAGE_READWRITE, 0, DWORD(bytes), name);
            Surface target{published[side].value
                               ? MapViewOfFile(published[side].value,
                                               FILE_MAP_WRITE, 0, 0, bytes)
                               : nullptr};
            if (!target.bits)
              throw std::bad_alloc();
            PreviewPlan one(r.width, r.height, visual, group, false);
            if (render_plan(one, cache, context, config, pool, nullptr,
                            static_cast<BYTE*>(target.bits), nullptr, {},
                            nullptr, 100, nullptr, &drawings, side == 1)
                    .fallback)
              throw std::runtime_error("Cannot render editing layer");
            edit->groups |= 1 << side;
          }
          if (skins && skins->count) {
            if (skins->count > 20)
              throw std::invalid_argument("Invalid onion count");
            timeline_surface_name(name, parent, serial, request, 2);
            if (published[2].value)
              CloseHandle(published[2].value);
            published[2].value =
                CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                                   PAGE_READWRITE, 0, DWORD(bytes), name);
            Surface surface{published[2].value
                                ? MapViewOfFile(published[2].value,
                                                FILE_MAP_WRITE, 0, 0, bytes)
                                : nullptr};
            if (!surface.bits)
              throw std::bad_alloc();
            auto* tint = static_cast<BYTE*>(surface.bits);
            memset(tint, 255, bytes);
            for (unsigned i = 0; i < skins->count; ++i) {
              const auto& skin = skins->items[i];
              if (!wmemchr(skin.path, 0, MAX_PATH) || skin.opacity > 255)
                continue;
              PreviewPlan one(r.width, r.height, visual, {fs::path(skin.path)},
                              false);
              if (render_plan(one, cache, context, config, pool, nullptr,
                              pixels, nullptr, {}, nullptr, 100, nullptr,
                              &drawings, true)
                      .fallback)
                continue;
              pool.parallel((r.height + 63) / 64, [&](size_t band) {
                size_t start = band * 64 * r.width * 4;
                size_t end = std::min(bytes, start + size_t(64) * r.width * 4);
                for (size_t k = start; k < end; k += 4) {
                  unsigned alpha = pixels[k + 3] * skin.opacity / 255;
                  if (!alpha)
                    continue;
                  for (int ch = 0; ch < 3; ++ch) {
                    unsigned color = (skin.color >> (8 * ch)) & 255;
                    tint[k + ch] = BYTE(
                        tint[k + ch] * (65025 - alpha * (255 - color)) / 65025);
                  }
                }
              });
            }
            edit->groups |= 4;
            // Onion masks use the worker scratch surface, so the next warm
            // request must restore its pixels even on a held exposure.
            previous_bank = -1;
          }
        } catch (const std::exception&) {
          edit->failed = 1;
        }
        InterlockedExchange(&r.response, request);
        if (WaitForSingleObject(go.value, INFINITE) != WAIT_OBJECT_0)
          return 2;
        continue;
      }
      if (edit)
        edit->failed = 0;
      if (changed) {
        DisplayFrame display{dw, dh};
        const bool reduce = dw != r.width || dh != r.height;
        PreviewPlan one(r.width, r.height, visual, paths, missing);
        if (paths.size() > MaxFrameInputs) {
          auto image = one.render_frame(0);
          write_frame(cache, {}, image, pool, pixels, false, config.disk_mib);
        } else if (render_plan(one, cache, context, config, pool, nullptr,
                               pixels, nullptr, {}, nullptr, 100,
                               reduce ? &display : nullptr, &drawings)
                       .fallback) {
          if (edit)
            edit->failed = 1;
          else
            throw std::runtime_error("Cannot render exposure " +
                                     std::to_string(frame + 1));
        }
        if (reduce && !display.ready &&
            scale_frame(pixels, r.width, r.height, pixels, dw, dh)) {
          display.ready = true;
          if (!display.path.empty()) {
            try {
              store_pixels(cache, display.path, dw, dh,
                           {pixels, size_t(dw) * dh * 4}, config.disk_mib);
            } catch (const std::bad_alloc&) {
            }  // The current frame is still usable.
          }
        }
        if (viewport) {
          viewport->image_width = display.ready ? dw : r.width;
          viewport->image_height = display.ready ? dh : r.height;
        }
        last_width = dw;
        last_height = dh;
        previous = std::move(paths);
        previous_missing = missing;
        previous_bank = visual.show_score_layer;
      }
      if (exporting) {
        if (!(changed || !video.repeat ? video.write(video.encoder, pixels)
                                       : video.repeat(video.encoder)))
          throw std::runtime_error("Cannot encode frame");
        InterlockedExchange(&r.progress, n + 1);
        if (n + 1 == r.frames) {
          if (!video.finish(video.encoder))
            throw std::runtime_error("Cannot finalize video");
          break;
        }
      } else {
        // Older timelines ignore progress; newer ones skip repainting held
        // frames.
        if (changed)
          InterlockedExchange(&r.progress, request);
        InterlockedExchange(&r.response, request);
        if (WaitForSingleObject(go.value, INFINITE) != WAIT_OBJECT_0)
          return 2;
      }
    }
    InterlockedExchange(&r.state, PreviewComplete);
    return 0;
  } catch (const std::exception& e) {
    MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, r.error, 256);
    InterlockedExchange(&r.state, PreviewError);
    return 1;
  }
}
}  // namespace motion_preview
