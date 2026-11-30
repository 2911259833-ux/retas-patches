#ifndef STYLOS_RIDICULOUS_INBETWEENER_LABELS_H_
#define STYLOS_RIDICULOUS_INBETWEENER_LABELS_H_

#include <windows.h>

enum {
  KeyLabelLength = 24,
  LabelWidth = 192,
  LabelHeight = 24,
  LabelStride = LabelWidth / 8
};
typedef struct {
  unsigned width, height;
  BYTE rows[LabelHeight][LabelStride];
} KeyLabel;

BOOL make_label(KeyLabel* label, const WCHAR* text);

#endif  // STYLOS_RIDICULOUS_INBETWEENER_LABELS_H_
