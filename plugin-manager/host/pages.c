#define UNICODE
#include <windows.h>
#include <commctrl.h>
#include "modules.h"
#include "../../retas-devkit/retas.h"

enum { TabsId = 0x6e65, ListId = 0x6e66, Finish = WM_APP + 0x492 };

typedef struct {
    HWND child;
    LoadedPlugin *module;
} Page;
typedef struct {
    HWND tabs, list, tree, native, empty;
    UINT count;
    BOOL accepted;
    Page pages[];
} Dialog;

static void rename_native_plugins(HWND tree) {
    for (HTREEITEM i = TreeView_GetRoot(tree); i; i = TreeView_GetNextSibling(tree, i)) {
        WCHAR label[96];
        TVITEMW v = {.mask = TVIF_TEXT, .hItem = i, .pszText = label, .cchTextMax = ARRAYSIZE(label)};
        if (TreeView_GetItem(tree, &v) &&
            (!lstrcmpW(label, L"插件") || !lstrcmpW(label, L"プラグイン") ||
             !lstrcmpiW(label, L"Plugins") || !lstrcmpiW(label, L"Plug-in"))) {
            v.pszText = L"原版插件";
            TreeView_SetItem(tree, &v);
            break;
        }
    }
}

static HWND visible_native_page(HWND dialog, Dialog *d) {
    for (HWND h = NULL; (h = FindWindowExW(dialog, h, L"#32770", NULL)); ) {
        if (!(GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE))
            continue;
        UINT i = 0;
        while (i < d->count && d->pages[i].child != h)
            ++i;
        if (i == d->count)
            return h;
    }
    return NULL;
}

static void display_selection(HWND dialog, Dialog *d) {
    BOOL plugins = TabCtrl_GetCurSel(d->tabs) == 1;
    if (plugins && !d->native) {
        d->native = visible_native_page(dialog, d);
        if (d->native)
            ShowWindow(d->native, SW_HIDE);
    }
    ShowWindow(d->tree, plugins ? SW_HIDE : SW_SHOWNA);
    ShowWindow(d->list, plugins ? SW_SHOWNA : SW_HIDE);
    int index = (int)SendMessageW(d->list, LB_GETCURSEL, 0, 0);
    for (UINT i = 0; i < d->count; ++i)
        ShowWindow(d->pages[i].child, plugins && (int)i == index ? SW_SHOWNA : SW_HIDE);
    ShowWindow(d->empty, plugins && !d->count ? SW_SHOWNA : SW_HIDE);
    if (!plugins && d->native) {
        ShowWindow(d->native, SW_SHOWNA);
        d->native = NULL;
    }
}

static void load_pages(HWND dialog, Dialog *d) {
    UINT requested = (UINT)(UINT_PTR)RemovePropW(GetAncestor(dialog, GA_ROOTOWNER), RETAS_PAGE_PROPERTY);
    RECT area;
    GetWindowRect(GetDlgItem(dialog, 1763), &area);
    MapWindowPoints(NULL, dialog, (POINT *)&area, 2);
    int selected = 0;
    for (LoadedPlugin *p = modules; p; p = p->next) {
        if (!p->callbacks.create_page)
            continue;
        HWND child = p->callbacks.create_page(dialog, area);
        if (!child)
            continue;
        ShowWindow(child, SW_HIDE);
        if (SendMessageW(d->list, LB_ADDSTRING, 0, (LPARAM)p->title) < 0) {
            DestroyWindow(child);
            continue;
        }
        if (requested && (requested == p->page || requested == p->legacyPage)) {
            selected = (int)d->count;
            TabCtrl_SetCurSel(d->tabs, 1);
        }
        d->pages[d->count++] = (Page){child, p};
    }
    if (d->count)
        SendMessageW(d->list, LB_SETCURSEL, selected, 0);
    else {
        d->empty = CreateWindowW(L"STATIC", L"当前没有已启用的插件提供设置页。", WS_CHILD,
            area.left, area.top, area.right-area.left, area.bottom-area.top, dialog, NULL, NULL, NULL);
        SendMessageW(d->empty, WM_SETFONT, SendMessageW(d->tabs, WM_GETFONT, 0, 0), FALSE);
    }
    rename_native_plugins(d->tree);
    display_selection(dialog, d);
}

static LRESULT CALLBACK dialog_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    Dialog *d = (Dialog *)data;
    if (msg == Finish) {
        load_pages(w, d);
        return 0;
    }
    if (msg == WM_NOTIFY && lp && ((NMHDR *)lp)->hwndFrom == d->tabs) {
        if (((NMHDR *)lp)->code == TCN_SELCHANGE)
            display_selection(w, d);
        return 0;
    }
    if (msg == WM_COMMAND && (HWND)lp == d->list) {
        if (HIWORD(wp) == LBN_SELCHANGE)
            display_selection(w, d);
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        d->accepted = TRUE;
        for (UINT i = 0; i < d->count; ++i)
            if (d->pages[i].module->callbacks.stage_page)
                d->pages[i].module->callbacks.stage_page(d->pages[i].child);
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL))
        d->accepted = FALSE;
    if (msg == WM_DESTROY && d->accepted)
        for (UINT i = 0; i < d->count; ++i)
            if (d->pages[i].module->callbacks.accept_page)
                d->pages[i].module->callbacks.accept_page(d->pages[i].child);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(w, dialog_proc, id);
        HeapFree(GetProcessHeap(), 0, d);
    }
    return DefSubclassProc(w, msg, wp, lp);
}

INT_PTR WINAPI CanvasPreferences(HWND w, WPARAM wp, LPARAM lp) {
    typedef INT_PTR (__cdecl *NativeInit)(HWND, WPARAM, LPARAM);
    INT_PTR result = ((NativeInit)((BYTE *)GetModuleHandleW(NULL) + 0xdcc0))(w, wp, lp);
    HWND tree = GetDlgItem(w, 1762);
    if (!tree || !GetDlgItem(w, 1763))
        return result;
    UINT count = 0;
    for (LoadedPlugin *p = modules; p; p = p->next)
        if (p->callbacks.create_page)
            ++count;
    Dialog *d = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d) + count * sizeof(Page));
    if (!d)
        return result;
    d->tree = tree;
    RECT r;
    GetWindowRect(tree, &r);
    MapWindowPoints(NULL, w, (POINT *)&r, 2);
    int width = r.right - r.left, height = r.bottom - r.top;
    WPARAM font = SendMessageW(tree, WM_GETFONT, 0, 0);
    d->tabs = CreateWindowW(WC_TABCONTROLW, L"", WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS,
        r.left, r.top, width, height, w, (HMENU)TabsId, NULL, NULL);
    SendMessageW(d->tabs, WM_SETFONT, font, FALSE);
    TCITEMW tab = {.mask = TCIF_TEXT, .pszText = L"环境"};
    TabCtrl_InsertItem(d->tabs, 0, &tab);
    tab.pszText = L"插件";
    TabCtrl_InsertItem(d->tabs, 1, &tab);
    RECT label;
    if (!TabCtrl_GetItemRect(d->tabs, 1, &label))
        goto failed;
    int header = label.bottom + 2;
    d->list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        r.left, r.top + header, width, height - header, w, (HMENU)ListId, NULL, NULL);
    if (!d->list || !SetWindowSubclass(w, dialog_proc, TabsId, (DWORD_PTR)d))
        goto failed;
    SendMessageW(d->list, WM_SETFONT, font, FALSE);
    SetWindowPos(d->tabs, tree, r.left, r.top, width, header, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowPos(tree, NULL, r.left, r.top + header, width, height - header, SWP_NOZORDER | SWP_NOACTIVATE);
    PostMessageW(w, Finish, 0, 0);
    return result;
failed:
    if (d->list) DestroyWindow(d->list);
    if (d->tabs) DestroyWindow(d->tabs);
    HeapFree(GetProcessHeap(), 0, d);
    return result;
}
INT_PTR WINAPI MidpointPreferences(HWND w, WPARAM wp, LPARAM lp) { return CanvasPreferences(w, wp, lp); }
