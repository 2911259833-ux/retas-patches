/* Build as an x86 Windows console application with Zig, linking user32,
   comctl32, advapi32, comdlg32, shell32, ole32. Pass a new backup path. */
#include "../../stylos/modifier-manager/manager.c"
#undef NDEBUG
#include <assert.h>
int wmain(int argc, WCHAR** argv) {
  assert(argc == 2);
  reset(&draft);
  assert(valid_profile(&draft, PROFILE_SIZE(&draft)));
  assert(uses_space(&draft));
  assert(effect(&draft, Pen, VectorDraw, 9, 1) == ModDragZoom);
  assert(effect(&draft, RETAS_LINE_TOOL_ID, VectorDraw, 2, 1) == ModLineToggle);
  assert(valid_rule((Rule){RETAS_LINE_TOOL_ID, 0, 3, ModLineToggle}));
  assert(effect(&draft, RETAS_LINE_TOOL_ID, VectorDraw, 4, 1) == ModLineDraw);
  assert(effect(&draft, RETAS_LINE_TOOL_ID, VectorDraw, 6, 1) == ModLineDrawToggle);
  draft.rules[draft.count++] = (Rule){RETAS_LINE_TOOL_ID, 0, 1, ModLineDraw};
  assert(effect(&draft, RETAS_LINE_TOOL_ID, VectorDraw, 3, 1) == ModLineDrawToggle);
  --draft.count;
  draft.rules[draft.count++] = (Rule){RETAS_LINE_TOOL_ID, 0, 2, ModNone};
  assert(effect(&draft, RETAS_LINE_TOOL_ID, VectorDraw, 2, 1) == ModNone);
  --draft.count;
  assert(valid_rule((Rule){0, 0, 3, ModDragZoom}));
  assert(!valid_rule((Rule){0, 0, NumberRow + 3, ModDragZoom}));
  live = draft;
  live.rules[live.count++] = (Rule){0, 0, 9, ModNative};
  assert(effect(&live, Pen, VectorDraw, 9, 1) == ModNative);
  live = draft;
  live.flags &= ~SpaceModifier;
  assert(effect(&live, Pen, VectorDraw, 10, 1) == ModNative);
  assert(effect(&live, Pen, VectorDraw, 9, 1) == ModNative);
  assert(restore_mode(&draft, &live) && !uses_space(&draft));
  assert(find_rule(&draft, 0, 0, 10) >= 0);
  draft.flags |= SpaceModifier;
  assert(effect(&draft, Pen, VectorDraw, 10, 1) == ModRotate);
  live.version = 1;
  live.flags = BrushLeft;
  assert(valid_profile(&live, PROFILE_SIZE(&live)) && uses_space(&live));
  migrate_hand(&live, TRUE);
  assert(live.version == 2 && default_hand(&live) == 8 && uses_space(&live));
  migrate_hand(&live, FALSE);
  assert(default_hand(&live) == 8 && (live.flags & BrushLeft));
  live.rules[live.count++] = (Rule){0, VectorDraw, 8, ModNone};
  assert(effect(&live, Pen, VectorDraw, 8, default_hand(&live)) == ModNone);
  assert(effect(&live, Pen, 0x12000200, 8, default_hand(&live)) == Hand);
  assert(effect(&draft, Pen, VectorDraw, 2, 1) == Smooth);
  assert(effect(&draft, Pen, VectorDraw, 4, 1) == Joint);
  assert(effect(&draft, Bucket, VectorDraw, 4, 1) == Joint);
  assert(effect(&draft, Bucket, 0x12000200, 4, 1) == Dropper);
  assert(effect(&draft, Pen, 0x12000200, 4, 1) == ModNative);
  assert(effect(&draft, Pen, VectorDraw, 5, 8) == ModBrush);
  assert(effect(&draft, Pen, VectorDraw, 8, 8) == Hand);
  assert(effect(&draft, Pen, VectorDraw, NumberRow + 4, 8) == ModLights);
  assert(effect(&draft, Pen, VectorDraw, NumberRow + 1, 8) == ModNone);
  Rule* override = &draft.rules[draft.count++];
  *override = (Rule){Bucket, VectorDraw, 4, ModToolParent};
  assert(effect(&draft, Bucket, VectorDraw, 4, 1) == Dropper);
  override->action = ModLayerParent;
  assert(effect(&draft, Bucket, VectorDraw, 4, 1) == Joint);
  override->action = ModCommon;
  assert(effect(&draft, Bucket, VectorDraw, 4, 1) == ModNative);
  override->action = ModNone;
  assert(effect(&draft, Bucket, VectorDraw, 4, 1) == ModNone);
  assert(!valid_rule((Rule){Bucket, 0, 1, ModToolParent}));
  assert(!valid_rule((Rule){0, 0, 1, ModCommon}));
  assert(!valid_rule((Rule){0, 0, NumberRow + 1, ModBrush}));
  draft.flags = BrushLeft | BrushMagnify;
  assert(archive_write(argv[1], &draft, FALSE, NULL));
  assert(!archive_write(argv[1], &draft, FALSE, NULL));
  FILETIME created;
  assert(archive_read(argv[1], &live, &created));
  assert(!memcmp(&live, &draft, PROFILE_SIZE(&draft)));
  assert(!uses_space(&live));
  draft.flags |= SpaceModifier;
  assert(archive_write(argv[1], &draft, TRUE, &created));
  assert(archive_read(argv[1], &live, NULL) && uses_space(&live));
  HANDLE f =
      CreateFileW(argv[1], GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
  assert(f != INVALID_HANDLE_VALUE);
  DWORD size = GetFileSize(f, NULL), wrote;
  SetFilePointer(f, size - 1, NULL, FILE_BEGIN);
  assert(WriteFile(f, "\xff", 1, &wrote, NULL));
  CloseHandle(f);
  assert(!archive_read(argv[1], &live, NULL));
  return 0;
}
