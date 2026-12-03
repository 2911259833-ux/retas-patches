#pragma once
#define ZoomPage 101
#define FactorSlider 102
#define FactorEdit 103
#define ReverseDirection 104
#ifndef RC_INVOKED
#include <windows.h>
double zoom_factor(void);
BOOL zoom_reversed(void);
BOOL init_preferences(HINSTANCE module);
HWND WINAPI create_settings(HWND parent, RECT area);
void WINAPI accept_settings(HWND page);
#endif
