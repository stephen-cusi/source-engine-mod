#ifndef OPGM_PHYSICSOBJECT_QUERY_H
#define OPGM_PHYSICSOBJECT_QUERY_H

class IPhysicsObject;

#define OPGM_PHYSICSOBJECT_QUERY_VERSION "OPGMPhysicsObjectQuery001"

class IOPGMPhysicsObjectQuery
{
public:
	virtual float GetBuoyancyRatio( const IPhysicsObject *object ) const = 0;
};

#endif
