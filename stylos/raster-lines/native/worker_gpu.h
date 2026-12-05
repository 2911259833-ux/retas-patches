#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>
#endif

// MoltenVK on CrossOver cannot compile ncnn's half-vector activation shader.
inline bool worker_fp16_arithmetic(bool gpu) {
#ifdef _WIN32
  if (gpu) {
    using HostVersion = void (CDECL *)(const char**, const char**);
    auto query = reinterpret_cast<HostVersion>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_host_version"));
    const char *system = nullptr, *release = nullptr;
    if (query) query(&system, &release);
    if (system && std::strcmp(system, "Darwin") == 0) return false;
  }
#endif
  return gpu;
}

inline const char* worker_precision(bool gpu) {
  if (!gpu) return "CPU FP32";
  return worker_fp16_arithmetic(gpu) ? "Vulkan FP16" : "Vulkan FP16 storage / FP32 arithmetic";
}

// The Windows worker exits after one page. Release Vulkan before Intel ICD
// unload.
struct WorkerGpu {
  bool active = false;
  ~WorkerGpu() {
#ifdef _WIN32
    if (active) {
      using Destroy = void (*)();
      auto destroy = reinterpret_cast<Destroy>(GetProcAddress(
          GetModuleHandleW(L"ncnn.dll"), "?destroy_gpu_instance@ncnn@@YAXXZ"));
      if (destroy)
        destroy();
    }
#endif
  }
};
