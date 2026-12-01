#ifndef STYLOS_RIDICULOUS_INBETWEENER_SPRITES_H_
#define STYLOS_RIDICULOUS_INBETWEENER_SPRITES_H_

#include <windows.h>

typedef enum { Blip, Boom, Newline, SpriteCount } SpriteKind;

typedef struct {
  const DWORD* pixels;
  int stride, size;
} SpriteFrame;

BOOL load_sprites(void);
SpriteFrame sprite_frame(SpriteKind kind, DWORD age);

#endif  // STYLOS_RIDICULOUS_INBETWEENER_SPRITES_H_
