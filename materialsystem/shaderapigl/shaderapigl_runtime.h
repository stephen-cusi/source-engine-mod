#ifndef SHADERAPIGL_RUNTIME_H
#define SHADERAPIGL_RUNTIME_H
#include "renderbackend/irenderdevice.h"
IRenderDevice *GL46_GetDevice();
bool GL46_InitRenderer(int width, int height);
void GL46_ShutdownRenderer();
void GL46_GetBackBufferSize(int &width, int &height);
void GL46_SetBackBufferSize(int width, int height);
void GL46_Clear(bool color, bool depth, bool stencil);
void GL46_FlushDraws();
void GL46_PresentFrame();
void GL46_InvalidateBatchState();
void GL46_SetClearColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a);
#endif
