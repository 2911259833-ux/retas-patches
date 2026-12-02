#pragma once
#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/plugin.h"
BOOL WINAPI InitTaskPage(const RetasHost*, RetasPlugin*);
int task_display(void);
void save_display(int mode);
