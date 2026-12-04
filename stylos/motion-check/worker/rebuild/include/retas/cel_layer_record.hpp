#pragma once
#include "document.hpp"
namespace retas {
// Length-prefixed editable layer payload for the native RCArchive reader.
Bytes encode_cel_layer_record(const Layer& layer);
}
