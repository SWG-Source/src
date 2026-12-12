// ======================================================================
//
// ProjectileManager.cpp
//
// Copyright 2003 Sony Online Entertainment
//
// ======================================================================

#include "serverGame/FirstServerGame.h"
#include "serverGame/ProjectileManager.h"

#include "serverGame/ConnectionServerConnection.h"
#include "serverGame/Client.h"
#include "serverGame/ConfigServerGame.h"
#include "serverGame/CreatureObject.h"
#include "serverGame/MissileManager.h"
#include "serverGame/PlayerShipController.h"
#include "serverGame/PvpInternal.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipObject.h"
#include "serverNetworkMessages/GameConnectionServerMessages.h"
#include "serverScript/GameScriptObject.h"
#include "serverScript/ScriptFunctionTable.h"
#include "serverScript/ScriptParameters.h"
#include "sharedCollision/CollisionProperty.h"
#include "sharedCollision/CollisionWorld.h"
#include "sharedCollision/Extent.h"
#include "sharedCollision/SpatialDatabase.h"
#include "sharedGame/GameObjectTypes.h"
#include "sharedGame/SharedObjectTemplate.h"
#include "sharedGame/SharedTangibleObjectTemplate.h"
#include "sharedGame/ShipChassisSlotType.h"
#include "swgSharedUtility/Attributes.h"
#include "sharedMath/MultiShape.h"
#include "sharedMathArchive/TransformArchive.h"
#include "sharedNetworkMessages/CreateMissileMessage.h"
#include "sharedNetworkMessages/CreateProjectileMessage.h"
#include "sharedNetworkMessages/UpdateMissileMessage.h"
#include "sharedObject/Appearance.h"
#include "sharedObject/AppearanceTemplate.h"
#include "sharedObject/CellProperty.h"
#include "sharedObject/NetworkIdManager.h"
#include "sharedTerrain/TerrainObject.h"

// ======================================================================

namespace ProjectileManagerNamespace
{

	// ======================================================================

	class Projectile
	{
	public:

		// ----------------------------------------------------------------------

		Projectile(ShipObject &owner, NetworkId const &gunnerId, int weaponIndex, int projectileIndex, int targetedComponent, float startDeltaTime, Vector const &position_w, Vector const &direction_w, float length, float speed, float duration, bool fromAutoTurret, bool isBeam) :
			m_owner(&owner),
			m_gunnerId(gunnerId),
			m_weaponIndex(weaponIndex),
			m_projectileIndex(projectileIndex),
			m_targetedComponent(targetedComponent),
			m_startDeltaTime(startDeltaTime),
			m_position_w(position_w),
			m_direction_w(direction_w),
			m_length(length),
			m_speed(speed),
			m_duration(duration),
			m_fromAutoTurret(fromAutoTurret)
		{

				if (isBeam)
				{
					//-- offset transform used for beam positioning
					m_position_w = m_owner->rotateTranslate_w2o(m_position_w);
					m_direction_w = m_owner->rotate_w2o(m_direction_w);
					m_length = m_speed * m_duration;
				}
		}

		// ----------------------------------------------------------------------

		Projectile(Projectile const &rhs) :
			m_owner(rhs.m_owner),
			m_gunnerId(rhs.m_gunnerId),
			m_weaponIndex(rhs.m_weaponIndex),
			m_projectileIndex(rhs.m_projectileIndex),
			m_targetedComponent(rhs.m_targetedComponent),
			m_startDeltaTime(rhs.m_startDeltaTime),
			m_position_w(rhs.m_position_w),
			m_direction_w(rhs.m_direction_w),
			m_length(rhs.m_length),
			m_speed(rhs.m_speed),
			m_duration(rhs.m_duration),
			m_fromAutoTurret(rhs.m_fromAutoTurret)
		{
		}

		//----------------------------------------------------------------------

		Projectile() :
			m_owner(nullptr),
			m_gunnerId(NetworkId::cms_invalid),
			m_weaponIndex(0),
			m_projectileIndex(0),
			m_targetedComponent(0),
			m_startDeltaTime(0.0f),
			m_position_w(),
			m_direction_w(),
			m_length(0.0f),
			m_speed(0.0f),
			m_duration(0.0f),
			m_fromAutoTurret(false)
		{
		}

		// ----------------------------------------------------------------------

		~Projectile()
		{
		}

		// ----------------------------------------------------------------------

		bool update(float const elapsedTime, bool isBeam)
		{
			// If the object no longer exists, kill the projectile
			if (!m_owner.getPointer())
				return false;
				
			//-- for beam weapons, the m_position_w and m_direction_w vectors are actually in the ship's object space, not world space.
			//-- these values are not changed by this update() method

			Vector projectilePosition_w;
			Vector projectilePath;

			Vector moveAmountThisFrame;

			if (isBeam)
			{
				projectilePosition_w = m_owner->rotateTranslate_o2w(m_position_w);
				projectilePath = m_owner->rotate_o2w(m_direction_w * m_length);
			}
			else
			{
				// Move the projectile appropriately for the amount of time passed.  Return whether the projectile should still exist.
				// If the projectile collides with something or its time expires, it should no longer exist.
				moveAmountThisFrame = m_direction_w * (m_speed * elapsedTime);
				projectilePath = moveAmountThisFrame + (m_direction_w * m_length);
				
				//-- We need to take into consideration that the object has actually been 
				//   advanced forward in time by the time it makes it into the ProjectileManager.
				//   The very first update should be from where the proijectile originated.
				//   To catch potential cheaters, we will not allow this time to be beyond 0.25 seconds.
				projectilePosition_w = m_position_w;
				if (m_startDeltaTime > 0.f)
				{
					float const deltaTime = std::min(m_startDeltaTime, 0.25f);
					m_startDeltaTime = 0.f;
					
					Vector const positionOffset_w(m_direction_w * m_speed * deltaTime);
					projectilePosition_w -= positionOffset_w;
					projectilePath += positionOffset_w;
				}
			}

			// Get all objects that collide with the line segment from m_position_w to endPosition.  Don't collide with the owner.
			float const projectileSize = 1.f;
			Capsule const projectileCapsule_w(Sphere(projectilePosition_w, projectileSize), projectilePath);
			ColliderList collidedWith;
			CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals), CellProperty::getWorldCellProperty(), true, projectileCapsule_w, collidedWith);

			Object * closestObject = nullptr;
			float smallestTime = 0.0f;
			Vector collisionPosition_o;

			for (ColliderList::const_iterator i = collidedWith.begin(); i != collidedWith.end(); ++i)
			{
				Object &collider = NON_NULL(*i)->getOwner();
				if (projectileCollidesWith(collider))
				{
					// find which object it collided with first, and when
					BaseExtent const * const extent_l = (*i)->getExtent_l();
					if (extent_l == nullptr)
						WARNING(true, ("ProjectileManager collided with object with nullptr extent. [%s], appearance=[%s]", collider.getDebugName(), collider.getAppearanceTemplateName()));
					else
					{
						Vector const start_o = collider.rotateTranslate_w2o(projectilePosition_w);
						Vector const end_o = collider.rotateTranslate_w2o(projectilePosition_w + projectilePath);
						float time;
						if (extent_l->intersect(start_o, end_o, nullptr, &time))
						{
							if (!closestObject || time < smallestTime)
							{
								closestObject = &collider;
								smallestTime = time;
								collisionPosition_o = Vector::linearInterpolate(start_o, end_o, time);
							}
						}
					}
				}
			}

			// Debug ground gunnery deliberately remains a selected-target assist, not a lock-on.
			// Preserve the first exact physical collision so terrain and structures still block it.
			CreatureObject * const assistedTarget = getSelectedDebugNpcTarget();
			if (assistedTarget)
			{
				Vector targetCenter_w = assistedTarget->findPosition_w();
				float targetRadius = 0.5f;
				Appearance const * const targetAppearance = assistedTarget->getAppearance();
				if (targetAppearance)
				{
					Sphere const & targetSphere_o = targetAppearance->getSphere();
					targetCenter_w = assistedTarget->rotateTranslate_o2w(targetSphere_o.getCenter());
					targetRadius = std::max(targetRadius, targetSphere_o.getRadius());
				}

				Vector const projectileEnd_w = projectilePosition_w + projectilePath;
				Vector const closestPoint_w = targetCenter_w.findClosestPointOnLineSegment(projectilePosition_w, projectileEnd_w);
				float const assistedRadius = targetRadius + 3.0f;
				if ((closestPoint_w - targetCenter_w).magnitudeSquared() <= assistedRadius * assistedRadius)
				{
					float const pathMagnitudeSquared = projectilePath.magnitudeSquared();
					float const assistedTime = pathMagnitudeSquared > 0.0f ? clamp(0.0f, (closestPoint_w - projectilePosition_w).dot(projectilePath) / pathMagnitudeSquared, 1.0f) : 0.0f;
					if (!closestObject || assistedTime < smallestTime)
					{
						closestObject = assistedTarget;
						smallestTime = assistedTime;
						collisionPosition_o = assistedTarget->rotateTranslate_w2o(closestPoint_w);
					}
				}
			}

			if (closestObject)
			{
				ServerObject * const so = closestObject->asServerObject();
				if (so)
					trigger(*so, collisionPosition_o);
				
				return false;
			}
			
			if (!isBeam)
			{
				// update the position and remaining duration
				m_position_w += moveAmountThisFrame;
				m_duration -= elapsedTime;
			}

			return m_duration > 0.0f;
		}

		// ----------------------------------------------------------------------

		bool canAttackShip(ShipObject const &actorShip, ShipObject const &targetShip) const
		{
			if (!Pvp::canAttack(actorShip, targetShip))
				return false;

			bool const atmosphericPlayerPvp =
				!ServerWorld::isSpaceScene() &&
				actorShip.isPlayerShip() &&
				targetShip.isPlayerShip() &&
				(actorShip.getObjVars().hasItem("atmosphericFlight.active") || targetShip.getObjVars().hasItem("atmosphericFlight.active"));

			return !atmosphericPlayerPvp || ConfigServerGame::getAtmosphericFlightPvpEnabled();
		}

		// ----------------------------------------------------------------------

		bool projectileCollidesWith(Object const &target) const
		{
			// Projectiles collide with anything that isn't a friendly, visible, non-capital ship
			ShipObject const * const actorShip = m_owner.getPointer();
			ShipObject const * const targetShip = target.asServerObject() ? target.asServerObject()->asShipObject() : 0;
			if (   actorShip != &target
			    && !target.getKill()
			    && (   !targetShip
			        || (   targetShip->isVisible()
			            && (   targetShip->isCapitalShip()
			                || canAttackShip(*actorShip, *targetShip)))))
				return true;
			return false;
		}

		// ----------------------------------------------------------------------

		void trigger(ServerObject &target, Vector const & collisionPosition_o) const
		{
			// Our projectile has hit a server object. Fire off a OnShipHit Trigger for that object.
			// If our object is a ship, then we check PvP rules before damaging the target.
			ShipObject * const actorShip = m_owner.getPointer();
			ShipObject * const targetShip = target.asShipObject();

/*
			DEBUG_REPORT_LOG(actorShip && targetShip, ("%s shooting %s (%s).\n",
				actorShip->getNetworkId().getValueString().c_str(),
				targetShip->getNetworkId().getValueString().c_str(),
				Pvp::canAttack(*actorShip, *targetShip) ? "allowed" : "denied"));
*/

			if ( actorShip )
			{
				// For small ships, a hit anywhere on the ship counts as hitting the selected target.  For capital ships,
				// it detects what component was actually hit
				int actualComponentHit = m_targetedComponent;

				if (targetShip && targetShip->isCapitalShip())
				{
					actualComponentHit = targetShip->findTargetChassisSlotByPosition(collisionPosition_o);
				}
				
				// trigger target that it was hit
				{
					ScriptParams params;
					params.addParam(actorShip->getNetworkId());
					params.addParam(m_weaponIndex);
					params.addParam(false);
					params.addParam(static_cast<int>(0));
					params.addParam(actualComponentHit);
					params.addParam(m_fromAutoTurret);
					params.addParam(collisionPosition_o.x);
					params.addParam(collisionPosition_o.y);
					params.addParam(collisionPosition_o.z);
					if(!targetShip) // For Non ship objects. Just trigger the event.
						IGNORE_RETURN(target.getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HIT, params));
					if(targetShip  && canAttackShip(*actorShip, *targetShip)) // For ship objects AND PvP rule is OK
					{
						// Trigger event and decrease ship HP.
						IGNORE_RETURN(target.getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HIT, params));
						targetShip->setNumberOfHits(targetShip->getNumberOfHits() + 1);	
					}
				}

				// trigger attacker that they hit
				{
					ScriptParams params;
					params.addParam(target.getNetworkId());
					params.addParam(m_weaponIndex);
					params.addParam(actualComponentHit);
					IGNORE_RETURN(actorShip->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HITTING, params));
				}

				applyDebugNpcDamage(target);
			}
		}

		// ----------------------------------------------------------------------

		void applyDebugNpcDamage(ServerObject &target) const
		{
			ShipObject * const actorShip = m_owner.getPointer();
			CreatureObject * const gunner = getDebugNpcGunner();
			CreatureObject * const targetCreature = target.asCreatureObject();
			if (!actorShip || !gunner || !targetCreature || !isEligibleDebugNpcTarget(*targetCreature))
				return;

			int const currentHealth = targetCreature->getAttribute(Attributes::Health);
			if (currentHealth <= 0)
				return;

			int const weaponSlot = static_cast<int>(ShipChassisSlotType::SCST_weapon_0) + m_weaponIndex;
			float const minimumDamage = actorShip->getWeaponDamageMinimum(weaponSlot);
			float const maximumDamage = actorShip->getWeaponDamageMaximum(weaponSlot);
			int const weaponDamage = std::max(1, static_cast<int>((minimumDamage + maximumDamage) * 0.5f));
			int const damage = std::min(weaponDamage, currentHealth);

			targetCreature->applyAtmosphericFlightDebugDamage(damage, gunner->getNetworkId(), actorShip->getNetworkId());
		}

		// ----------------------------------------------------------------------

		CreatureObject * getDebugNpcGunner() const
		{
			if (!ConfigServerGame::getAtmosphericFlightDebugNpcGunneryEnabled() || ServerWorld::isSpaceScene() || m_fromAutoTurret)
				return nullptr;

			ShipObject * const actorShip = m_owner.getPointer();
			if (!actorShip || !actorShip->getObjVars().hasItem("atmosphericFlight.active"))
				return nullptr;

			Object * const gunnerNetworkObject = NetworkIdManager::getObjectById(m_gunnerId);
			ServerObject * const gunnerObject = gunnerNetworkObject ? gunnerNetworkObject->asServerObject() : nullptr;
			CreatureObject * const gunner = gunnerObject ? gunnerObject->asCreatureObject() : nullptr;
			return gunner && gunner->getClient() ? gunner : nullptr;
		}

		// ----------------------------------------------------------------------

		bool isEligibleDebugNpcTarget(CreatureObject const & targetCreature) const
		{
			// This rejection is intentionally unconditional: debug gunnery never bypasses player PvP rules.
			if (targetCreature.isPlayerControlled())
				return false;

			if (targetCreature.isDead() || targetCreature.isIncapacitated() || targetCreature.isMountable() ||
				targetCreature.getMasterId() != NetworkId::cms_invalid || PvpInternal::isPet(targetCreature))
				return false;

			SharedTangibleObjectTemplate const * const targetTemplate = dynamic_cast<SharedTangibleObjectTemplate const *>(targetCreature.getSharedTemplate());
			ShipObject const * const actorShip = m_owner.getPointer();
			return targetTemplate && targetTemplate->getTargetable() && actorShip && actorShip->findPosition_w().magnitudeBetween(targetCreature.findPosition_w()) <= 500.0f;
		}

		// ----------------------------------------------------------------------

		CreatureObject * getSelectedDebugNpcTarget() const
		{
			CreatureObject * const gunner = getDebugNpcGunner();
			if (!gunner)
				return nullptr;

			Object * const targetNetworkObject = NetworkIdManager::getObjectById(gunner->getLookAtTarget());
			ServerObject * const targetObject = targetNetworkObject ? targetNetworkObject->asServerObject() : nullptr;
			CreatureObject * const targetCreature = targetObject ? targetObject->asCreatureObject() : nullptr;
			return targetCreature && isEligibleDebugNpcTarget(*targetCreature) ? targetCreature : nullptr;
		}

		// ----------------------------------------------------------------------

		ShipObject * getOwner()
		{
			return m_owner.getPointer();
		}

	private:

		Watcher<ShipObject> m_owner;
		NetworkId m_gunnerId;
		int m_weaponIndex;
		int m_projectileIndex;
		int m_targetedComponent;
		float m_startDeltaTime;
		Vector m_position_w;
		Vector m_direction_w;
		float m_length;
		float m_speed;
		float m_duration;
		bool m_fromAutoTurret;
	};

	// ======================================================================

	std::vector<Projectile> s_projectiles;

	//----------------------------------------------------------------------

	typedef std::pair<NetworkId /* ship id */, int /*weaponIndex */> ShipWeaponPair;
	typedef std::map<ShipWeaponPair, Projectile> ProjectileMap;
	ProjectileMap s_projectileBeamMap;

	//----------------------------------------------------------------------

	void sendAtmosphericMissileMessage(ShipObject const &owner, GameNetworkMessage const &message)
	{
		typedef std::map<ConnectionServerConnection *, std::vector<NetworkId> > DistributionList;
		DistributionList distributionList;
		typedef std::set<Client *> ObserverList;
		ObserverList const &observers = owner.getObservers();
		for (ObserverList::const_iterator iter = observers.begin(); iter != observers.end(); ++iter)
		{
			ServerObject const * const characterObject = (*iter)->getCharacterObject();
			if (characterObject)
				distributionList[(*iter)->getConnection()].push_back(characterObject->getNetworkId());
		}

		for (DistributionList::const_iterator iter = distributionList.begin(); iter != distributionList.end(); ++iter)
		{
			GameClientMessage const gameClientMessage(iter->second, true, message);
			iter->first->send(gameClientMessage, true);
		}
	}

	//----------------------------------------------------------------------

	bool findAtmosphericSpaceBombImpact(Vector const &source_w, Vector direction_w, float const range, Vector &impact_w)
	{
		TerrainObject const * const terrain = TerrainObject::getConstInstance();
		if (!terrain || direction_w.magnitudeSquared() <= 0.0f)
			return false;

		direction_w.normalize();
		float previousDistance = 0.0f;
		float const step = 5.0f;
		for (float distance = step; distance <= range + step; distance += step)
		{
			float const clampedDistance = std::min(distance, range);
			Vector const point = source_w + direction_w * clampedDistance;
			float terrainHeight = 0.0f;
			if (terrain->getHeight(point, terrainHeight) && point.y <= terrainHeight)
			{
				float low = previousDistance;
				float high = clampedDistance;
				for (int iteration = 0; iteration < 8; ++iteration)
				{
					float const middle = (low + high) * 0.5f;
					Vector const sample = source_w + direction_w * middle;
					float sampleHeight = 0.0f;
					if (terrain->getHeight(sample, sampleHeight) && sample.y <= sampleHeight)
						high = middle;
					else
						low = middle;
				}

				impact_w = source_w + direction_w * high;
				IGNORE_RETURN(terrain->getHeight(impact_w, impact_w.y));
				return true;
			}

			previousDistance = clampedDistance;
			if (clampedDistance >= range)
				break;
		}
		return false;
	}

	//----------------------------------------------------------------------

	class AtmosphericSpaceBomb
	{
	public:
		AtmosphericSpaceBomb(ShipObject &owner, int const missileId, float const timeToImpact) :
			m_owner(&owner),
			m_missileId(missileId),
			m_timeToImpact(timeToImpact)
		{
		}

		bool update(float const elapsedTime)
		{
			ShipObject * const owner = m_owner.getPointer();
			if (!owner)
				return false;

			m_timeToImpact -= elapsedTime;
			if (m_timeToImpact > 0.0f)
				return true;

			UpdateMissileMessage const impactMessage(m_missileId, NetworkId::cms_invalid, 0, UpdateMissileMessage::UT_hit);
			sendAtmosphericMissileMessage(*owner, impactMessage);
			return false;
		}

	private:
		Watcher<ShipObject> m_owner;
		int m_missileId;
		float m_timeToImpact;
	};

	std::vector<AtmosphericSpaceBomb> s_atmosphericSpaceBombs;
	int s_nextAtmosphericSpaceBombId = 1000000000;


	// ======================================================================
}
using namespace ProjectileManagerNamespace;

// ======================================================================

void ProjectileManager::create(Client const *gunnerClient, ShipObject &owner, int weaponIndex, int const projectileIndex, int const targetedComponent, float const startDeltaTime, Transform const & transform_p, float const length, float const speed, float const duration, bool const fromAutoTurret)
{
	bool const isBeam = owner.isBeamWeapon(weaponIndex);
	ServerObject const * const gunnerObject = gunnerClient ? gunnerClient->getCharacterObject() : nullptr;
	NetworkId const gunnerId = gunnerObject ? gunnerObject->getNetworkId() : NetworkId::cms_invalid;

	Projectile const projectile(owner, gunnerId, weaponIndex, projectileIndex, targetedComponent, startDeltaTime, transform_p.getPosition_p(), transform_p.getLocalFrameK_p(), length, speed, duration, fromAutoTurret, isBeam);

	if (isBeam)
	{
		s_projectileBeamMap[ShipWeaponPair(owner.getNetworkId(), weaponIndex)] = projectile;
	}
	else
	{
		// add the projectile to the active projectiles vector
		s_projectiles.push_back(projectile);
	}

	// send the projectile to all clients observing the owner except the owner
	// time is in the context of the connection server's sync stamp, so we need a unique message per connection server
	typedef std::map<ConnectionServerConnection *, std::vector<NetworkId> > DistributionList;
	DistributionList distributionList;

	//-- Build distribution list of clients observing ship, but don't include the client doing the firing
	{
		typedef std::set<Client *> ObserverList;
		ObserverList const & observers = owner.getObservers();
		for (ObserverList::const_iterator iter = observers.begin(); iter != observers.end(); ++iter)
		{
			if (*iter != gunnerClient)
			{
				ServerObject const * const characterObject = (*iter)->getCharacterObject();
				if (characterObject)
				{
					// Don't send projectiles to players in ships that are teleporting
					ShipObject const * const clientShip = ShipObject::getContainingShipObject(characterObject);
					if (!clientShip || !safe_cast<PlayerShipController const *>(clientShip->getController())->isTeleporting() || !clientShip->getPilot())
						distributionList[(*iter)->getConnection()].push_back(characterObject->getNetworkId());
				}
			}
		}
	}

	//-- Send CreateProjectileMessage to distribution list
	{
		for (DistributionList::const_iterator iter = distributionList.begin(); iter != distributionList.end(); ++iter)
		{
			CreateProjectileMessage const createProjectileMessage(owner.getShipId(), weaponIndex, projectileIndex, targetedComponent, transform_p, (*iter).first->getSyncStampLong());
			GameClientMessage const gameClientMessage(iter->second, false, createProjectileMessage);
			iter->first->send(gameClientMessage, true);
		}
	}
}

//----------------------------------------------------------------------

bool ProjectileManager::createAtmosphericSpaceBomb(Client const &pilotClient, ShipObject &owner, int const weaponIndex, int const missileType, Transform const &transform_p)
{
	UNREF(pilotClient);
	if (!ConfigServerGame::getAtmosphericFlightSpaceBombsEnabled() || ServerWorld::isSpaceScene() ||
		!owner.isPlayerShip() || !owner.getObjVars().hasItem("atmosphericFlight.active") || owner.isTurret(weaponIndex) ||
		(missileType != 12 && missileType != 13))
		return false;

	Vector const source_w = transform_p.getPosition_p();
	if (owner.findPosition_w().magnitudeBetween(source_w) > 100.0f)
		return false;

	float const range = std::min(400.0f, owner.getWeaponRange(weaponIndex));
	Vector impact_w;
	if (range <= 0.0f || !findAtmosphericSpaceBombImpact(source_w, transform_p.getLocalFrameK_p(), range, impact_w))
		return false;

	float const speed = MissileManager::getInstance().getSpeedByMissileType(missileType);
	if (speed <= 0.0f)
		return false;

	float const distance = source_w.magnitudeBetween(impact_w);
	float const timeToImpact = std::max(MissileManager::getInstance().getMinTimeByMissileType(missileType), distance / speed);
	int const missileId = s_nextAtmosphericSpaceBombId++;
	if (s_nextAtmosphericSpaceBombId < 1000000000)
		s_nextAtmosphericSpaceBombId = 1000000000;

	CreateMissileMessage const createMessage(missileId, owner.getNetworkId(), NetworkId::cms_invalid,
		source_w, impact_w, static_cast<int>(ceil(timeToImpact)), missileType, weaponIndex, ShipChassisSlotType::SCST_invalid);
	sendAtmosphericMissileMessage(owner, createMessage);
	s_atmosphericSpaceBombs.push_back(AtmosphericSpaceBomb(owner, missileId, timeToImpact));
	return true;
}

//----------------------------------------------------------------------

void ProjectileManager::stopBeam(ShipObject & shipOwner, int weaponIndex)
{
	ShipWeaponPair const key(shipOwner.getNetworkId(), weaponIndex);
	s_projectileBeamMap.erase(key);
}

// ----------------------------------------------------------------------

void ProjectileManager::update(float timePassed) // static
{
	{
		unsigned int i = 0;
		while (i < s_atmosphericSpaceBombs.size())
		{
			if (s_atmosphericSpaceBombs[i].update(timePassed))
				++i;
			else
			{
				s_atmosphericSpaceBombs[i] = s_atmosphericSpaceBombs[s_atmosphericSpaceBombs.size() - 1];
				s_atmosphericSpaceBombs.pop_back();
			}
		}
	}

	{
		// Call Projectile::update all projectiles, removing from the vector if Projectile::update() returns false
		unsigned int i = 0;
		while (i < s_projectiles.size())
		{
			if (s_projectiles[i].update(timePassed, false))
				++i;
			else
			{
				s_projectiles[i] = s_projectiles[s_projectiles.size()-1];
				s_projectiles.pop_back();
			}
		}
	}

	//--
	//-- Update the beam weapons
	//--

	{
		for (ProjectileMap::iterator it = s_projectileBeamMap.begin(); it != s_projectileBeamMap.end();)
		{
			ShipWeaponPair const & key = (*it).first;
			NetworkId const & shipId = key.first;
			int weaponIndex = key.second;
			Projectile & projectile = (*it).second;

			ShipObject * const shipObject = projectile.getOwner();

			if (nullptr == shipObject)
			{
				WARNING(true, ("ProjectileManager beam weapon [%d] for ship id [%s], ship object no longer exists.", weaponIndex, shipId.getValueString().c_str()));
			}
			else
			{
				if (shipObject->isBeamWeapon(weaponIndex))
				{
					if (!shipObject->isComponentFunctional(static_cast<int>(ShipChassisSlotType::SCST_weapon_first) + weaponIndex))
					{
						WARNING(true, ("ProjectileManager beam weapon [%d] for ship [%s] is no longer functional.", weaponIndex, shipId.getValueString().c_str()));
					}
					else
					{
						projectile.update(timePassed, true);
						++it;
						continue;
					}
				}
			}

			//-- this beam is no longer valid, remove it
			s_projectileBeamMap.erase(it++);
		}
	}
}

// ======================================================================

