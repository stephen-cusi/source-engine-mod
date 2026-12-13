#ifndef IMATERIALDECALS_H
#define IMATERIALDECALS_H

#include "tier1/interface.h"
#include "tier0/basetypes.h"

class IClientRenderable;
class IMaterial;
class Vector;

#define HL2SB_MATERIAL_DECALS_VERSION "HL2SBMaterialDecals001"

class IHL2SBMaterialDecals : public IBaseInterface
{
public:
	// Brush projections use model space. Studio projections use world space.
	virtual void ProjectMaterialDecal( IMaterial *material, IClientRenderable *target, int entity,
		const Vector &position, const Vector &normal, const color32 &color, float width, float height ) = 0;
};

#endif
