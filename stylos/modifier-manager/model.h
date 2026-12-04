#pragma once
#include "../../retas-devkit/modifiers.h"
#include "../../retas-devkit/line_selection.h"
#include <string.h>
#define TAG(a, b, c, d) \
  (((DWORD)(a) << 24) | ((DWORD)(b) << 16) | ((DWORD)(c) << 8) | (d))
enum {
  Hand = 0x48414e44,
  Pen = 0x50454e20,
  Eraser = 0x45524153,
  Bucket = 0x424b5420,
  Joint = 0x4a494e54,
  Smooth = 0x4c534d54,
  Dropper = 0x53505549,
  VectorDraw = 0x22100000
};
typedef struct {
  DWORD tool, layer, mask, action;
} Rule;
enum {
  MaxRules = 4096,
  NumberRow = 16,
  BrushFlagMask = 7,
  SpaceHandDefault = 8,
  SpaceModifier = 16
};
typedef struct {
  DWORD version, flags, count;
  Rule rules[MaxRules];
} Profile;
#define PROFILE_SIZE(p) (offsetof(Profile, rules) + (p)->count * sizeof(Rule))
static const Rule defaults[] = {{0, 0, 5, ModBrush},
                                {0, 0, 10, ModRotate},
                                {0, 0, NumberRow + 4, ModLights},
                                {0, VectorDraw, 2, Smooth},
                                {0, VectorDraw, 4, Joint},
                                {Bucket, 0, 4, Dropper},
                                {0x42525348, 0, 4, Dropper},
                                {0x41425253, 0, 4, Dropper},
                                {0x504e434c, 0, 4, Dropper},
                                {0x434c464c, 0, 4, Dropper},
                                {0x5350464c, 0, 4, Dropper},
                                {0x47524144, 0, 4, Dropper},
                                {0x4c434f4c, 0, 4, Dropper},
                                {0x5a4f4f4d, 0, 4, ModAuxAlt}};
static void reset(Profile* p) {
  p->version = 2;
  p->flags = BrushMagnify | SpaceModifier;
  p->count = ARRAYSIZE(defaults);
  memcpy(p->rules, defaults, sizeof(defaults));
}
static int find_rule(const Profile* p, DWORD tool, DWORD layer, UINT mask) {
  for (DWORD i = 0; i < p->count; i++) {
    const Rule* r = p->rules + i;
    if (r->tool == tool && r->layer == layer && r->mask == mask)
      return (int)i;
  }
  return -1;
}
static void migrate_hand(Profile* p, BOOL space) {
  if (p->version == 1) {
    p->flags = (p->flags & BrushFlagMask) | SpaceModifier |
               (space ? SpaceHandDefault : 0);
    p->version = 2;
  }
}
static UINT default_hand(const Profile* p) {
  return p->flags & SpaceHandDefault ? 8 : 1;
}
static BOOL uses_space(const Profile* p) {
  return p->version == 1 || (p->flags & SpaceModifier) != 0;
}
static BOOL restore_mode(Profile* backup, const Profile* current) {
  BOOL warn = !uses_space(current) && uses_space(backup);
  migrate_hand(backup, default_hand(current) == 8);
  backup->flags = (backup->flags & ~SpaceModifier) |
                  (uses_space(current) ? SpaceModifier : 0);
  return warn;
}
static DWORD effect(const Profile* p, DWORD tool, DWORD layer, UINT mask,
                    UINT handMask) {
  if ((mask & 8) && !uses_space(p))
    return ModNative;
  int i = find_rule(p, tool, layer, mask);
  if (i >= 0) {
    DWORD a = p->rules[i].action;
    if (a == ModToolParent)
      return effect(p, tool, 0, mask, handMask);
    if (a == ModLayerParent)
      return effect(p, 0, layer, mask, handMask);
    if (a == ModCommon)
      return effect(p, 0, 0, mask, handMask);
    return a;
  }
  if (tool == RETAS_LINE_TOOL_ID && mask && mask < NumberRow) {
    if (layer && find_rule(p, tool, 0, mask) >= 0)
      return effect(p, tool, 0, mask, handMask);
    if (mask == 2) return ModLineToggle;
    if (mask == 4) return ModLineDraw;
    // Compose the two independently bound modes, including custom chords.
    // A user's explicit rule for the exact chord wins above.
    for (UINT part = (mask - 1) & mask; part; part = (part - 1) & mask)
      if (effect(p, tool, layer, part, handMask) == ModLineDraw &&
          effect(p, tool, layer, mask ^ part, handMask) == ModLineToggle)
        return ModLineDrawToggle;
  }
  if (tool && layer) {
    if (find_rule(p, 0, layer, mask) >= 0)
      return effect(p, 0, layer, mask, handMask);
    return effect(p, tool, 0, mask, handMask);
  }
  if (tool || layer)
    return effect(p, 0, 0, mask, handMask);
  if (mask == 9)  // Ctrl+Space when no scope supplies an explicit binding.
    return ModDragZoom;
  if (mask == handMask)
    return Hand;
  return mask >= NumberRow ? ModNone : ModNative;
}
static BOOL valid_rule(Rule r) {
  if (!r.mask || r.mask >= 32 || r.mask == NumberRow)
    return FALSE;
  if (r.action == ModToolParent || r.action == ModLayerParent)
    return r.tool && r.layer;
  if (r.action == ModCommon)
    return r.tool || r.layer;
  if (r.mask & NumberRow)
    return r.action == ModLights || r.action == ModNone;
  if (r.action <= ModLineDrawToggle)
    return r.action != ModLights;
  for (int i = 0; i < 4; i++) {
    unsigned c = (r.action >> (8 * i)) & 255;
    if (c != ' ' && (c < 'A' || c > 'Z'))
      return FALSE;
  }
  return TRUE;
}
static BOOL valid_profile(const Profile* p, DWORD bytes) {
  if (bytes < offsetof(Profile, rules) ||
      (p->version != 1 && p->version != 2) ||
      p->flags > (p->version == 1
                      ? BrushFlagMask
                      : (SpaceModifier | SpaceHandDefault | BrushFlagMask)) ||
      p->count > MaxRules || bytes != PROFILE_SIZE(p))
    return FALSE;
  for (DWORD i = 0; i < p->count; i++)
    if (!valid_rule(p->rules[i]) ||
        find_rule(p, p->rules[i].tool, p->rules[i].layer, p->rules[i].mask) !=
            (int)i)
      return FALSE;
  return TRUE;
}
