#include "backup.inc"
typedef struct {
  DWORD value;
  const WCHAR* text;
} Choice;
static const Choice tools[] = {{Pen, L"钢笔"},
                               {Eraser, L"橡皮擦"},
                               {0x534c5452, L"选择描画（选取笔）"},
                               {0x42525348, L"笔刷"},
                               {0x41425253, L"喷枪"},
                               {0x504e434c, L"铅笔"},
                               {Bucket, L"油漆桶"},
                               {Dropper, L"吸管"},
                               {Joint, L"线连接"},
                               {Smooth, L"线平滑"},
                               {0x4c505553, L"线抓"},
                               {0x4c564f4c, L"修正线宽"},
                               {0x4c434f4c, L"替换颜色"},
                               {0x4c494e45, L"直线"},
                               {0x43555256, L"曲线"},
                               {0x53484150, L"图形"},
                               {0x504c4c4e, L"折线"},
                               {0x534c5243, L"矩形选择"},
                               {0x534c4c41, L"套索"},
                               {0x534c5744, L"魔棒"},
                               {0x534c4f42, L"选择对象"},
                               {0x434c464c, L"闭合区域填充"},
                               {0x5350464c, L"扩展填充"},
                               {0x4246494c, L"连续填充"},
                               {Hand, L"拖拽画布"},
                               {0x524f5420, L"旋转"},
                               {0x5a4f4f4d, L"缩放"},
                               {0x4c594d56, L"移动图层"},
                               {0x4c544d56, L"移动透光台"},
                               {0x54455854, L"文本"},
                               {0x47524144, L"渐变"},
                               {0x41424546, L"喷枪效果"},
                               {0x54585452, L"材质贴图"},
                               {0x44555354, L"去除杂点"},
                               {0x424c5552, L"模糊"}};
static const Choice layers[] = {
    {VectorDraw, L"矢量作画图层"}, {0x12000200, L"栅格作画图层"},
    {0x10040000, L"阴影指定图层"}, {0x24400000, L"矢量修正图层"},
    {0x14002000, L"栅格修正图层"}, {0x21200000, L"矢量上色图层"},
    {0x11000800, L"栅格上色图层"}, {0x11001000, L"栅格上色图层（另一类型）"},
    {0x10000100, L"普通栅格图层"}, {0x10000400, L"草稿图层"},
    {0x10010000, L"阴影图层"},     {0x18004000, L"指示图层"},
    {0x40000800, L"文本图层"},     {0x40001000, L"摄影框图层"},
    {0x40020000, L"消失点图层"}};
static const Choice actions[] = {{ModNative, L"Stylos 原工具操作"},
                                 {ModLineToggle, L"切换端点／整段选择"},
                                 {ModLineDraw, L"切换为沿线绘制"},
                                 {ModLineDrawToggle, L"沿线绘制并切换端点／整段"},
                                 {ModNone, L"无操作"},
                                 {ModBrush, L"拖拽调整笔刷大小"},
                                 {ModRotate, L"快速旋转"},
                                 {ModDragZoom, L"拖动缩放画布"},
                                 {ModAuxCtrl, L"原工具的 Ctrl 辅助操作"},
                                 {ModAuxShift, L"原工具的 Shift 辅助操作"},
                                 {ModAuxAlt, L"原工具的 Alt 辅助操作"},
                                 {ModAuxSpace, L"原工具的空格辅助操作"},
                                 {ModLights, L"切换透光台显示"}};
static DWORD currentTool, currentLayer, scope, mask;
static BOOL filling;
static void add(HWND d, int id, DWORD v, const WCHAR* name) {
  LRESULT row = SendDlgItemMessageW(d, id, CB_ADDSTRING, 0, (LPARAM)name);
  SendDlgItemMessageW(d, id, CB_SETITEMDATA, row, v);
}
static DWORD pick(HWND d, int id) {
  int i = (int)SendDlgItemMessageW(d, id, CB_GETCURSEL, 0, 0);
  return i < 0 ? 0 : (DWORD)SendDlgItemMessageW(d, id, CB_GETITEMDATA, i, 0);
}
static BOOL choose(HWND d, int id, DWORD v) {
  int n = (int)SendDlgItemMessageW(d, id, CB_GETCOUNT, 0, 0);
  for (int i = 0; i < n; i++)
    if ((DWORD)SendDlgItemMessageW(d, id, CB_GETITEMDATA, i, 0) == v) {
      SendDlgItemMessageW(d, id, CB_SETCURSEL, i, 0);
      return TRUE;
    }
  return FALSE;
}
static void add_unknown(HWND d, int id, DWORD v) {
  if (v && !choose(d, id, v)) {
    WCHAR name[48];
    swprintf(name, 48, id == 117 ? L"图层 %08lX" : L"工具 %08lX",
             (unsigned long)v);
    add(d, id, v, name);
    choose(d, id, v);
  }
}
static DWORD tool_scope(HWND d) {
  return (scope & 1) ? pick(d, 116) : 0;
}
static DWORD layer_scope(HWND d) {
  return (scope & 2) ? pick(d, 117) : 0;
}
static const WCHAR* action_name(DWORD a) {
  if (a == RETAS_LINE_TOOL_ID) return L"临时切换 · 线条选中";
  if (a == ModBrush && !hasBrush)
    return L"拖拽调整笔刷大小（插件未启用）";
  if (a == ModDragZoom && !hasDragZoom)
    return L"拖动缩放画布（插件未启用）";
  if (a == ModRotate && !hasRotate)
    return L"快速旋转（插件未启用）";
  for (UINT i = 0; i < ARRAYSIZE(actions); i++)
    if (actions[i].value == a)
      return actions[i].text;
  for (UINT i = 0; i < ARRAYSIZE(tools); i++)
    if (tools[i].value == a)
      return tools[i].text;
  return L"临时工具";
}
enum { Automatic = 0xfffffffe, Local = 0xffffffff };
static DWORD source(HWND d, UINT k) {
  int i = find_rule(&draft, tool_scope(d), layer_scope(d), k);
  if (i < 0)
    return Automatic;
  DWORD a = draft.rules[i].action;
  return a == ModNone || a == ModToolParent || a == ModLayerParent ||
                 a == ModCommon
             ? a
             : Local;
}
static const WCHAR* source_name(DWORD src) {
  switch (src) {
    case ModNone:
      return L"无操作";
    case Local:
      return L"本状态效果";
    case ModToolParent:
      return L"同本工具";
    case ModLayerParent:
      return L"同本图层";
    case ModCommon:
      return L"通用";
    default:
      return L"自动";
  }
}
static void editors(HWND d) {
  filling = TRUE;
  SendDlgItemMessageW(d, 126, CB_RESETCONTENT, 0, 0);
  add(d, 126, Automatic, L"自动");
  add(d, 126, ModNone, L"无操作");
  add(d, 126, Local, L"添加本状态效果");
  if (scope == 3) {
    add(d, 126, ModToolParent, L"同本工具");
    add(d, 126, ModLayerParent, L"同本图层");
  }
  if (scope)
    add(d, 126, ModCommon, L"通用");
  DWORD s = source(d, mask);
  choose(d, 126, s);
  SendDlgItemMessageW(d, 127, CB_RESETCONTENT, 0, 0);
  for (UINT i = 0; i < ARRAYSIZE(actions); i++) {
    DWORD a = actions[i].value;
    if (a >= ModLineToggle && a <= ModLineDrawToggle && !line_tool()) continue;
    if ((mask & NumberRow) ? (a != ModLights && a != ModNone)
                           : (a == ModLights))
      continue;
    add(d, 127, a, action_name(a));
  }
  if (!(mask & NumberRow)) {
    HWND t = GetDlgItem(d, 116);
    int n = (int)SendMessageW(t, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; i++) {
      WCHAR name[80], label[96];
      SendMessageW(t, CB_GETLBTEXT, i, (LPARAM)name);
      swprintf(label, 96, L"临时切换 · %ls", name);
      add(d, 127, SendMessageW(t, CB_GETITEMDATA, i, 0), label);
    }
  }
  DWORD a = active_effect(&draft, tool_scope(d), layer_scope(d), mask);
  choose(d, 127, a);
  EnableWindow(GetDlgItem(d, 126), mask != 0);
  EnableWindow(GetDlgItem(d, 127), mask && s == Local);
  filling = FALSE;
}
static void render(HWND d) {
  filling = TRUE;
  HWND list = GetDlgItem(d, 125);
  CheckRadioButton(d, 110, 113, 110 + scope);
  EnableWindow(GetDlgItem(d, 116), scope & 1);
  EnableWindow(GetDlgItem(d, 117), (scope & 2) != 0);
  DWORD filter = 0;
  EnableWindow(GetDlgItem(d, 123), uses_space(&draft));
  for (int j = 0; j < 4; j++)
    if (IsDlgButtonChecked(d, 120 + j))
      filter |= 1u << j;
  UINT special = IsDlgButtonChecked(d, 124) ? NumberRow : 0;
  ListView_DeleteAllItems(list);
  int selectedRow = -1;
  for (UINT k = 1; k < 16; k++) {
    if ((k & 8) && !uses_space(&draft))
      continue;
    if ((k & filter) != filter)
      continue;
    WCHAR chord[64] = L"";
    static const WCHAR* names[] = {L"Ctrl", L"Shift", L"Alt", L"空格"};
    for (int j = 0; j < 4; j++)
      if (k & (1u << j)) {
        if (*chord)
          wcscat(chord, L"+");
        wcscat(chord, names[j]);
      }
    if (special)
      wcscat(chord, L"＋数字");
    UINT key = k | special;
    LVITEMW item = {.mask = LVIF_TEXT | LVIF_PARAM,
                    .iItem = ListView_GetItemCount(list),
                    .pszText = chord,
                    .lParam = key};
    int i = ListView_InsertItem(list, &item);
    if (key == mask)
      selectedRow = i;
    ListView_SetItemText(list, i, 1, (WCHAR*)source_name(source(d, key)));
    DWORD a = active_effect(&draft, tool_scope(d), layer_scope(d), key);
    ListView_SetItemText(list, i, 2, (WCHAR*)action_name(a));
  }
  if (selectedRow < 0)
    selectedRow = 0;
  LVITEMW item = {.iItem = selectedRow, .mask = LVIF_PARAM};
  mask = ListView_GetItem(list, &item) ? (UINT)item.lParam : 0;
  ListView_SetItemState(list, selectedRow, LVIS_SELECTED | LVIS_FOCUSED,
                        LVIS_SELECTED | LVIS_FOCUSED);
  ListView_EnsureVisible(list, selectedRow, FALSE);
  editors(d);
}
static void set_rule(HWND d, DWORD action) {
  DWORD t = tool_scope(d), l = layer_scope(d);
  int i = find_rule(&draft, t, l, mask);
  if (action == Automatic) {
    if (i >= 0)
      draft.rules[i] = draft.rules[--draft.count];
  } else {
    Rule r = {t, l, mask, action};
    if (!valid_rule(r))
      return;
    if (i < 0) {
      if (draft.count == MaxRules) {
        MessageBoxW(d, L"已达到设置条目上限。", L"修饰键设置", MB_OK);
        return;
      }
      i = (int)draft.count++;
    }
    draft.rules[i] = r;
  }
  render(d);
}
static INT_PTR CALLBACK editor_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INITDIALOG) {
    HWND list = GetDlgItem(d, 125);
    ListView_SetExtendedListViewStyle(
        list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    RECT r;
    GetClientRect(list, &r);
    const WCHAR* cols[] = {L"按键组合", L"设置来源", L"实际触发的操作"};
    for (int i = 0; i < 3; i++) {
      LVCOLUMNW col = {.mask = LVCF_WIDTH | LVCF_TEXT,
                       .pszText = (WCHAR*)cols[i],
                       .cx = (r.right - 20) *
                             (i == 0   ? 29
                              : i == 1 ? 20
                                       : 51) /
                             100};
      ListView_InsertColumn(list, i, &col);
    }
    for (UINT i = 0; i < ARRAYSIZE(tools); i++)
      add(d, 116, tools[i].value, tools[i].text);
    if (line_tool()) add(d, 116, RETAS_LINE_TOOL_ID, L"线条选中");
    for (UINT i = 0; i < ARRAYSIZE(layers); i++)
      add(d, 117, layers[i].value, layers[i].text);
    BYTE* m = manager();
    for (DWORD i = 0; i < num(m, 0x24); i++) {
      BYTE* g = ptr(ptr(m, 0xc), i * 4);
      for (DWORD j = 0; j < num(g, 0x20); j++)
        add_unknown(d, 116, num(ptr(ptr(g, 8), j * 4), 0x10));
    }
    for (DWORD i = 0; i < draft.count; i++)
      add_unknown(d, 117, draft.rules[i].layer);
    add_unknown(d, 116, currentTool);
    add_unknown(d, 117, currentLayer);
    choose(d, 116, currentTool ? currentTool : Pen);
    choose(d, 117, currentLayer ? currentLayer : VectorDraw);
    EnableWindow(GetDlgItem(d, 114), currentTool && currentLayer);
    scope = 0;
    mask = 5;
    render(d);
    return TRUE;
  }
  if (msg == WM_NOTIFY && !filling) {
    NMLISTVIEW* n = (NMLISTVIEW*)lp;
    if (n->hdr.idFrom == 125 && n->hdr.code == LVN_ITEMCHANGED &&
        (n->uNewState & LVIS_SELECTED)) {
      mask = (UINT)n->lParam;
      editors(d);
    }
  }
  if (msg != WM_COMMAND || filling)
    return FALSE;
  int id = LOWORD(wp), notify = HIWORD(wp);
  if (id == IDCANCEL) {
    EndDialog(d, 0);
    return TRUE;
  }
  if (id == IDOK) {
    if (save_profile(&draft)) {
      live = draft;
      EndDialog(d, 1);
    } else
      MessageBoxW(d, L"保存失败，设置仍在面板中。", L"修饰键设置",
                  MB_ICONERROR);
    return TRUE;
  }
  if (id >= 110 && id <= 113) {
    scope = id - 110;
    render(d);
  }
  if (id == 114) {
    scope = 3;
    choose(d, 116, currentTool);
    choose(d, 117, currentLayer);
    render(d);
  }
  if (id == 115 &&
      open_config_backups(d)) {
    render(d);
  }
  if (id == 131 &&
      MessageBoxW(d, L"将本面板的所有状态恢复为默认设置？", L"修饰键设置",
                  MB_YESNO | MB_DEFBUTTON2) == IDYES) {
    DWORD options = draft.flags & (BrushFlagMask | SpaceModifier);
    reset(&draft);
    draft.flags = options;
    render(d);
  }
  if ((id == 116 || id == 117) && notify == CBN_SELCHANGE)
    render(d);
  if (id >= 120 && id <= 124)
    render(d);
  if (id == 126 && notify == CBN_SELCHANGE) {
    DWORD s = pick(d, 126);
    if (s == Local) {
      s = active_effect(&draft, tool_scope(d), layer_scope(d), mask);
      if (s == ModNone)
        s = (mask & NumberRow) ? ModLights : ModNative;
    }
    set_rule(d, s);
  }
  if (id == 127 && notify == CBN_SELCHANGE)
    set_rule(d, pick(d, 127));
  return FALSE;
}
static void open_editor(HWND owner) {
  BYTE* v = frame_view();
  currentTool = v ? tool_id(v) : 0;
  currentLayer = num(layer_of(v), 0x24);
  draft = live;
  editing = TRUE;
  INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_LISTVIEW_CLASSES};
  InitCommonControlsEx(&controls);
  DialogBoxW(module, MAKEINTRESOURCEW(101), owner, editor_proc);
  editing = FALSE;
}
