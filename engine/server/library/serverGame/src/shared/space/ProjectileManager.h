// ======================================================================
//
// ProjectileManager.h
//
// Copyright 2003 Sony Online Entertainment
//
// ======================================================================

#ifndef INCLUDED_ProjectileManager_H
#define INCLUDED_ProjectileManager_H

// ======================================================================

class Client;
class ShipObject;
class Transform;
class Vector;

// ======================================================================

class ProjectileManager
{
public:

	static void create(Client const *gunnerClient, ShipObject &owner, int weaponIndex, int projectileIndex, int targetedComponent, float startDeltaTime, Transform const & transform_p, float length, float speed, float duration, bool const fromAutoTurret, uint32 syncStampLong);
	static bool resolveGroundMissileImpact(ShipObject const &owner, Vector &impact_w, bool &targeted);
	static bool createAtmosphericSpaceBomb(Client const &pilotClient, ShipObject &owner, int weaponIndex, int missileType, Transform const &transform_p, Vector const *groundImpact_w);
	static void stopBeam(ShipObject & shipOwner, int weaponIndex);
	static void update(float timePassed);
};

// ======================================================================

#endif // INCLUDED_ProjectileManager_H

