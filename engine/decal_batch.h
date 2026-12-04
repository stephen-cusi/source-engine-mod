// Decal polygon admission shared by surface and displacement batching.
// Independent of IMesh so limits and forward progress can be tested without a renderer.
#ifndef ENGINE_DECAL_BATCH_H
#define ENGINE_DECAL_BATCH_H

enum DecalBatchAction_t
{
	DECAL_BATCH_SKIP,
	DECAL_BATCH_APPEND,
	DECAL_BATCH_FLUSH
};

inline DecalBatchAction_t DecalBatch_GetAction( int nPolygonVerts, int nMaxVerts, int nMaxIndices,
	int nVertCount, int nIndexCount, int nBatchCount, int nBatchCapacity,
	bool bMeshActive, bool bNewBatch, int &nPolygonIndices )
{
	nPolygonIndices = 0;
	// A fan with fewer than three vertices produces no triangles. A polygon
	// that cannot fit an empty mesh must not repeatedly flush that same mesh.
	if ( nPolygonVerts < 3 || nMaxVerts < 3 || nMaxIndices < 3 || nBatchCapacity <= 0 ||
		nPolygonVerts > nMaxVerts || nPolygonVerts - 2 > nMaxIndices / 3 )
		return DECAL_BATCH_SKIP;

	nPolygonIndices = 3 * ( nPolygonVerts - 2 );
	if ( bMeshActive && ( nPolygonVerts > nMaxVerts - nVertCount ||
		nPolygonIndices > nMaxIndices - nIndexCount || ( bNewBatch && nBatchCount >= nBatchCapacity ) ) )
		return DECAL_BATCH_FLUSH;

	return DECAL_BATCH_APPEND;
}

#endif
