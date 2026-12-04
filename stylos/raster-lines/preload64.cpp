#define NOMINMAX
#include <windows.h>

#include "../line-selection/hit_cache.hpp"
#include "cache.hpp"
#include "retas/batch_image_codec.hpp"
#include "retas/cel_preview_decode.hpp"
int wmain(int argc, wchar_t** argv) {
  if (argc < 5 || argc > 7)
    return 2;
  try {
    if (argc == 7 && !SetEnvironmentVariableW(L"STYLOS_RASTER_THREADS", argv[6])) return 2;
    unsigned long size = std::stoul(argv[2]);
    if (size < 10 || size > 256u * 1024 * 1024)
      return 2;
    HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, argv[1]);
    if (!map)
      return 2;
    auto p = (const uint8_t*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, size);
    if (!p)
      return 2;
    std::string ext = argc >= 6 ? std::filesystem::path(argv[5]).string() : "cel";
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    std::span<const uint8_t> bytes{p, size};
    auto doc = [&] {
      if (ext == "cel" || ext == "dga") return retas::decode_cel_for_preview(bytes);
      auto codecs = retas::default_batch_image_codecs();
      auto codec = codecs.find(ext);
      if (!codec || !codec->decode) throw std::runtime_error("Unsupported source image");
      return codec->decode(ext, bytes, {}).data;
    }();
    UnmapViewOfFile(p);
    CloseHandle(map);
    for (auto& layer : doc.layers)
      layer.common.flags[1] = 0;
    for (size_t i = 0; i < doc.layers.size(); ++i) {
      auto& layer = doc.layers[i];
      if ((layer.family >> 28) != 1)
        continue;
      doc.current_layer = int(i);
      layer.common.flags[1] = 1;
      layer.common.opacity = 100;
      inbetween::Frame image(doc);
      std::filesystem::path entry;
      auto lines = inbetween::cached_lines(image, argv[3], argv[4], &entry);
      inbetween::prepare_hits(image, entry, lines);
      inbetween::trim_cache(entry.parent_path());
      layer.common.flags[1] = 0;
    }
    return 0;
  } catch (const std::exception&) {
    return 1;
  }
}
