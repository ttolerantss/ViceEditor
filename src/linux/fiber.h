// ViceEditor on Linux - fibers for the script loop (vise/host_vise.cpp).
#pragma once
#include <windows.h>

void *ConvertThreadToFiber(void *);
BOOL ConvertFiberToThread();
BOOL IsThreadAFiber();
void *GetCurrentFiber();
void *CreateFiber(SIZE_T stack, void (*fn)(void *), void *arg);
void SwitchToFiber(void *to);
