// Standalone regression: cl /EHsc /W4 /WX engine/decal_batch_test.cpp
#include "decal_batch.h"
#include <stdio.h>

static int s_failures;
static void Check( bool condition, const char *name )
{
	printf( "%s %s\n", condition ? "PASS" : "FAIL", name );
	if ( !condition ) ++s_failures;
}

struct BatchSimulation
{
	int maxVerts, maxIndices;
	int verts, indices, batches, submittedMeshes, submittedIndices, accepted, skipped;
	int firstMeshBatches;
	bool active;
	BatchSimulation( int vertexLimit = 8192, int indexLimit = 32768 )
		: maxVerts(vertexLimit), maxIndices(indexLimit), verts(0), indices(0), batches(0),
		  submittedMeshes(0), submittedIndices(0), accepted(0), skipped(0), firstMeshBatches(0), active(false) {}
	void Flush()
	{
		Check( active && batches > 0 && indices > 0, "flush only an initialized populated mesh" );
		Check( verts <= maxVerts && indices <= maxIndices && batches <= 128, "submitted mesh stays inside every capacity" );
		if ( submittedMeshes == 0 ) firstMeshBatches = batches;
		++submittedMeshes;
		submittedIndices += indices;
		active = false;
	}
	void Add( int count, bool newBucket )
	{
		int polygonIndices;
		DecalBatchAction_t action = DecalBatch_GetAction( count, maxVerts, maxIndices,
			verts, indices, batches, 128, active, newBucket, polygonIndices );
		if ( action == DECAL_BATCH_SKIP ) { ++skipped; return; }
		if ( action == DECAL_BATCH_FLUSH ) Flush();
		if ( !active ) { active = true; verts = indices = batches = 0; newBucket = true; }
		if ( newBucket ) ++batches;
		verts += count;
		indices += polygonIndices;
		++accepted;
	}
};

int main()
{
	BatchSimulation buckets;
	for ( int i = 0; i < 129; ++i ) buckets.Add(4, true);
	buckets.Flush();
	Check( buckets.accepted == 129 && buckets.submittedMeshes == 2 && buckets.firstMeshBatches == 128 &&
		buckets.batches == 1 && buckets.submittedIndices == 129 * 6,
		"129 material/lightmap buckets split 128+1 without dropping the current or remaining decals" );

	BatchSimulation sameBucket;
	for ( int i = 0; i < 128; ++i ) sameBucket.Add(3, true);
	sameBucket.Add(4, false);
	Check( sameBucket.submittedMeshes == 0 && sameBucket.batches == 128 && sameBucket.accepted == 129,
		"a full batch table still accepts geometry into the current bucket" );
	sameBucket.Flush();

	BatchSimulation indices(8192, 9);
	indices.Add(4, true); indices.Add(4, true); indices.Flush();
	Check( indices.submittedMeshes == 2 && indices.submittedIndices == 12,
		"quad fan reserves six indices, not two: 6+6 cannot fit a nine-index mesh" );

	BatchSimulation exact(4, 6);
	exact.Add(4, true);
	Check( exact.submittedMeshes == 0 && exact.verts == 4 && exact.indices == 6,
		"a polygon that exactly fills an empty mesh does not end an uninitialized mesh" );
	exact.Add(4, true); exact.Flush();
	Check( exact.submittedMeshes == 2 && exact.accepted == 2, "exact capacity flush makes forward progress" );

	BatchSimulation invalid(5, 9);
	invalid.Add(0, true); invalid.Add(1, true); invalid.Add(2, true); invalid.Add(6, true);
	Check( invalid.skipped == 4 && !invalid.active && invalid.submittedMeshes == 0,
		"degenerate and oversized polygons never allocate empty batches or repeatedly flush" );
	invalid.Add(3, true); invalid.Flush();
	Check( invalid.accepted == 1 && invalid.submittedIndices == 3,
		"valid decal after an invalid polygon is still drawn" );

	int polygonIndices = -1;
	Check( DecalBatch_GetAction(4, 8192, 32768, 8192, 32768, 128, 128, false, true, polygonIndices) == DECAL_BATCH_APPEND &&
		polygonIndices == 6, "a new sort tree ignores counts from the already submitted previous mesh" );
	Check( DecalBatch_GetAction(4, 8192, 0, 0, 0, 0, 128, false, true, polygonIndices) == DECAL_BATCH_SKIP &&
		polygonIndices == 0, "backend zero index capacity cannot create a retry or uninitialized End" );
	Check( DecalBatch_GetAction(4, 8192, -1, 0, 0, 0, 128, false, true, polygonIndices) == DECAL_BATCH_SKIP,
		"negative backend index capacity is rejected" );
	Check( DecalBatch_GetAction(4, 8192, 32768, 0, 0, 0, 0, false, true, polygonIndices) == DECAL_BATCH_SKIP,
		"zero batch capacity is rejected" );
	Check( DecalBatch_GetAction(2147483647, 2147483647, 2147483647, 0, 0, 0, 128, false, true, polygonIndices) == DECAL_BATCH_SKIP &&
		polygonIndices == 0, "oversized polygon cannot overflow triangle-index multiplication" );

	printf( "RESULT: %s (%d failures)\n", s_failures ? "FAIL" : "PASS", s_failures );
	return s_failures ? 1 : 0;
}
