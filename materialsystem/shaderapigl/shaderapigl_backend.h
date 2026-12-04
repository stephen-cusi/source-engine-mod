// Native shader API mesh submission contract. CPU pointers remain valid for the
// synchronous GL46_DrawMesh call and its material RenderPass callbacks only.
#ifndef SHADERAPIGL_BACKEND_H
#define SHADERAPIGL_BACKEND_H
#pragma once
#include "materialsystem/imesh.h"

struct GL46MeshData
{
	IMesh *m_pMesh;
	IMaterial *m_pMaterial;
	VertexFormat_t m_VertexFormat;
	MaterialPrimitiveType_t m_PrimitiveType;
	const unsigned char *m_pVertices;
	int m_nVertexCount;
	int m_nVertexStride;
	VertexDesc_t m_VertexDesc;
	const unsigned char *m_pColorVertices;
	VertexDesc_t m_ColorDesc;
	int m_nColorVertexOffset;
	int m_nColorVertexCount;
	const unsigned char *m_pFlexVertices;
	VertexDesc_t m_FlexDesc;
	int m_nFlexOffsetInBytes;
	int m_nFlexVertexCount;
	const unsigned short *m_pIndices;
	int m_nIndexCount;
	int m_nFirstIndex;
	int m_nDrawIndexCount;
};

void GL46_DrawMesh(const GL46MeshData &mesh);
bool GL46_GetMeshData(IMesh *mesh, GL46MeshData &data);
bool GL46_RunMeshSelfTest();
#endif
