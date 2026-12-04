#define NOMINMAX
#include <windows.h>

#include "cache.hpp"
#include "retas/cel_preview_decode.hpp"
int wmain(int argc, wchar_t** argv) {
  if (argc != 5)
    return 2;
  try {
    unsigned long size = std::stoul(argv[2]);
    if (size < 10 || size > 256u * 1024 * 1024)
      return 2;
    HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, argv[1]);
    if (!map)
      return 2;
    auto p = (const uint8_t*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, size);
    if (!p)
      return 2;
    auto doc = retas::decode_cel_for_preview({p, size});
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
      inbetween::cached_lines(inbetween::Frame(doc), argv[3], argv[4]);
      layer.common.flags[1] = 0;
    }
    return 0;
  } catch (const std::exception&) {
    return 1;
  }
}
