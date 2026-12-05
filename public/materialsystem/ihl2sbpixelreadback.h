#ifndef IHL2SBPIXELREADBACK_H
#define IHL2SBPIXELREADBACK_H

#include "bitmap/imageformat.h"
#include "interface.h"

#define HL2SB_MATERIAL_PIXEL_READBACK_VERSION "HL2SBMaterialPixelReadback001"
#define HL2SB_SHADER_PIXEL_READBACK_VERSION "HL2SBShaderPixelReadback001"

class IHL2SBPixelReadback : public IBaseInterface
{
public:
	virtual bool ReadPixelsWithStatus( int x, int y, int width, int height,
		unsigned char *pData, ImageFormat dstFormat ) = 0;
};

#endif
