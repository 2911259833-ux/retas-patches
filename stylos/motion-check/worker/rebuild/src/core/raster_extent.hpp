#pragma once
#include <cstdint>

namespace retas {
// 1-bit drawing planes can be stored at 8x the paper DPI in each axis.
inline bool valid_raster_extent(int w,int h,int depth){
    if(w<=0||h<=0||w>100000||h>100000)return false;
    const auto pixels=std::int64_t(w)*h;
    return pixels<=268435456 || (depth==1 && pixels<=8ll*268435456);
}
}
