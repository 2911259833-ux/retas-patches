#include "../../retas-devkit/line_selection.h"
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* p) {
  if (!host || !p || host->abi != 1 || p->size < sizeof(*p))
    return FALSE;
  const RetasRasterLines* lines = host->service(RETAS_RASTER_LINES);
  return lines && lines->add(METHOD_ID, METHOD_LABEL, METHOD_EXE);
}
