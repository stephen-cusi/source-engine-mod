#ifndef OPGM_MOTIONCONTROLLER_H
#define OPGM_MOTIONCONTROLLER_H
class CBaseEntity;
class IPhysicsObject;
void OPGM_StartMotionController(CBaseEntity *entity);
void OPGM_StopMotionController(CBaseEntity *entity);
void OPGM_EditMotionController(CBaseEntity *entity, IPhysicsObject *object, bool attach);
#endif
