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
#include "OutpostFlightFeed.h"
#include "serverGame/PlayerShipController.h"
#include "serverGame/PvpInternal.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipObject.h"
#include "serverNetworkMessages/GameConnectionServerMessages.h"
#include "serverScript/GameScriptObject.h"
#include "serverScript/ScriptFunctionTable.h"
#include "serverScript/ScriptParameters.h"
#include "sharedCollision/CollisionProperty.h"
#include "sharedCollision/CollisionInfo.h"
#include "sharedCollision/CollisionWorld.h"
#include "sharedCollision/Extent.h"
#include "sharedCollision/SpatialDatabase.h"
#include "sharedFoundation/ConfigFile.h"
#include "sharedDebug/Report.h"
#include "sharedGame/GameObjectTypes.h"
#include "sharedGame/SharedObjectTemplate.h"
#include "sharedGame/ShipChassisSlotType.h"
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

	int const cs_ratTargetCondition = 0x20000000; // atmospheric_target_practice / TangibleObject client marker
	int const cs_atmosphericHqTurret = 0x40000000; // atmospheric_base_turret.java
	float const cs_ratAimTolerance = 1.0f;

	bool findGroundContact(Vector const & start, Vector const & path, Sphere const & target, float tolerance, Vector & point, float & time)
	{
		float const lengthSquared = path.magnitudeSquared();
		if (lengthSquared <= 0.0f)
			return false;
		// Award at closest approach, not at the front edge of the expanded sphere.
		// This lets an exact obstruction before the target depth win.
		point = target.getCenter().findClosestPointOnLineSegment(start, start + path);
		float const radius = target.getRadius() + tolerance;
		if ((point - target.getCenter()).magnitudeSquared() > radius * radius)
			return false;
		time = clamp(0.0f, (point - start).dot(path) / lengthSquared, 1.0f);
		return true;
	}

	bool groundShotPathClear(Vector const & start, Vector const & end, ShipObject const & owner, TangibleObject const & target, char const ** reason = nullptr)
	{
		TerrainObject const * const terrain = TerrainObject::getConstInstance();
		if (!terrain)
		{
			if (reason) *reason = "missing-terrain";
			return false;
		}
		CollisionInfo terrainHit;
		if (terrain->collide(start, end, terrainHit))
		{
			if (reason) *reason = "terrain";
			return false;
		}
		ColliderList obstacles;
		Capsule const path(Sphere(start, 0.01f), end - start);
		CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals), CellProperty::getWorldCellProperty(), true, path, obstacles);
		for (ColliderList::const_iterator i = obstacles.begin(); i != obstacles.end(); ++i)
		{
			Object const & object = NON_NULL(*i)->getOwner();
			if (&object == &owner || &object == &target || object.getKill())
				continue;
			BaseExtent const * const extent = (*i)->getExtent_l();
			float time;
			if (extent && extent->intersect(object.rotateTranslate_w2o(start), object.rotateTranslate_w2o(end), nullptr, &time))
			{
				if (reason) *reason = "physical-object";
				return false;
			}
		}
		return true;
	}

	// ======================================================================

	class Projectile
	{
	public:

		// ----------------------------------------------------------------------

		Projectile(ShipObject &owner, int weaponIndex, int projectileIndex, int targetedComponent, float startDeltaTime, Vector const &position_w, Vector const &direction_w, float length, float speed, float duration, bool fromAutoTurret, bool isBeam, bool pilotShot, NetworkId const & selectedRatId, uint32 syncStampLong) :
			m_diagnostic(false),
			m_patrolTrace(false),
			m_syncStampLong(syncStampLong),
			m_diagnosticDepthReported(false),
			m_owner(&owner),
			m_selectedRatId(selectedRatId),
			m_shotOrigin_w(position_w - direction_w * (speed * clamp(0.0f, startDeltaTime, 0.25f))),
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

			if (pilotShot && owner.getObjVars().hasItem("outpost.motion.M431"))
				m_outpostShot = OutpostFlightFeed::fired(owner, weaponIndex, m_shotOrigin_w, direction_w,
					startDeltaTime, length, speed, duration);

			m_diagnostic = ConfigFile::getKeyBool("GameServer", "atmosphericRatDiagnostics", false) && getSelectedPracticeRat();
			if (!fromAutoTurret && !ServerWorld::isSpaceScene() && owner.isPlayerShip() &&
				ConfigFile::getKeyBool("GameServer", "atmosphericPatrolDiagnostics", false) &&
				owner.getObjVars().hasItem("atmosphericFlight.active"))
			{
				static unsigned samples = 0;
				m_patrolTrace = samples < 400;
				if (m_patrolTrace)
				{
					++samples;
					TangibleObject const * const target = getSelectedGroundTarget();
					Vector const root = target ? target->findPosition_w() : Vector::zero;
					Vector const origin = position_w - direction_w * (speed * startDeltaTime);
					REPORT_LOG(true, ("PATROL_FIRE stamp=%u ship=%s target=%s weapon=%d shipSpeed=%.1f range=%.1f marked=%d fallback=%d latency=%.4f "
						"origin=%.3f,%.3f,%.3f direction=%.6f,%.6f,%.6f root=%.3f,%.3f,%.3f start=%.3f,%.3f,%.3f\n",
						m_syncStampLong, owner.getNetworkId().getValueString().c_str(), selectedRatId.getValueString().c_str(), weaponIndex,
						owner.getCurrentSpeed(), speed * duration, target && target->hasCondition(cs_atmosphericHqTurret),
						getSelectedAtmosphericDefense() != nullptr, startDeltaTime, origin.x, origin.y, origin.z, direction_w.x, direction_w.y,
						direction_w.z, root.x, root.y, root.z, m_shotOrigin_w.x, m_shotOrigin_w.y, m_shotOrigin_w.z));
				}
			}
			if (m_diagnostic)
			{
				REPORT_LOG(true, ("RAT_DIAG_SERVER_FIRE ship=%s target=%s weapon=%d origin=(%.3f,%.3f,%.3f) direction=(%.6f,%.6f,%.6f) latency=%.4f speed=%.3f beam=%d\n",
					owner.getNetworkId().getValueString().c_str(),m_selectedRatId.getValueString().c_str(),weaponIndex,
					m_shotOrigin_w.x,m_shotOrigin_w.y,m_shotOrigin_w.z,direction_w.x,direction_w.y,direction_w.z,startDeltaTime,speed,isBeam));
			}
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
			m_diagnostic(rhs.m_diagnostic),
			m_patrolTrace(rhs.m_patrolTrace),
			m_syncStampLong(rhs.m_syncStampLong),
			m_diagnosticDepthReported(rhs.m_diagnosticDepthReported),
			m_owner(rhs.m_owner),
			m_selectedRatId(rhs.m_selectedRatId),
			m_shotOrigin_w(rhs.m_shotOrigin_w),
			m_weaponIndex(rhs.m_weaponIndex),
			m_projectileIndex(rhs.m_projectileIndex),
			m_targetedComponent(rhs.m_targetedComponent),
			m_startDeltaTime(rhs.m_startDeltaTime),
			m_position_w(rhs.m_position_w),
			m_direction_w(rhs.m_direction_w),
			m_length(rhs.m_length),
			m_speed(rhs.m_speed),
			m_duration(rhs.m_duration),
			m_fromAutoTurret(rhs.m_fromAutoTurret),
			m_outpostShot(rhs.m_outpostShot)
		{
		}

		//----------------------------------------------------------------------

		Projectile() :
			m_diagnostic(false),
			m_patrolTrace(false),
			m_syncStampLong(0),
			m_diagnosticDepthReported(false),
			m_owner(nullptr),
			m_selectedRatId(NetworkId::cms_invalid),
			m_shotOrigin_w(),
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
			float const extra = m_outpostShot > 0 ? OutpostFlightFeed::sweepMargin() : 0.f;
			Capsule const projectileCapsule_w(Sphere(projectilePosition_w, projectileSize + extra), projectilePath);
			ColliderList collidedWith;
			CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals), CellProperty::getWorldCellProperty(), true, projectileCapsule_w, collidedWith);

			Object * closestObject = nullptr;
			float smallestTime = 0.0f;
			Vector collisionPosition_o;

			// For an enrolled shot pass the moving candidate set, actual
			// swept segment (including latency and bolt length), previous and
			// current centres, and exact object-space intersections. A coarse
			// sphere can never authorize damage by itself.
			struct Crossing
			{
				Object * body;
				float fraction;
				Vector local;
			};
			// Keep the stock winner for a failed sweep. A successful sweep
			// replaces end-pose tests only on bodies with usable history.
			Crossing unswept = { nullptr, 0.f, Vector::zero };
			std::vector<Crossing> crossings;
			std::vector<NetworkId> bodies;
			std::vector<float> step;
			if (m_outpostShot > 0)
			{
				if (collidedWith.size() > 4096 || !(elapsedTime > 0.f))
					m_outpostShot = 0;
				else
					step = { projectilePosition_w.x, projectilePosition_w.y, projectilePosition_w.z,
						projectilePath.x, projectilePath.y, projectilePath.z, elapsedTime, m_duration, m_length };
			}

			for (ColliderList::const_iterator i = collidedWith.begin(); i != collidedWith.end(); ++i)
			{
				Object &collider = NON_NULL(*i)->getOwner();
				if (projectileCollidesWith(collider))
				{
					// find which object it collided with first, and when
					BaseExtent const * const extent_l = (*i)->getExtent_l();
					if (!extent_l || !collider.getNetworkId().isValid())
						m_outpostShot = 0;
					if (extent_l == nullptr)
						WARNING(true, ("ProjectileManager collided with object with nullptr extent. [%s], appearance=[%s]", collider.getDebugName(), collider.getAppearanceTemplateName()));
					else
					{
						Vector const start_o = collider.rotateTranslate_w2o(projectilePosition_w);
						Vector const end_o = collider.rotateTranslate_w2o(projectilePosition_w + projectilePath);
						Transform const * const captured = m_outpostShot > 0 ? OutpostFlightFeed::previous(**i) : nullptr;
						if (captured)
						{
							Sphere const & sphere = (*i)->getBoundingSphere_l();
							Transform const & before = *captured;
							Vector const previous = before.rotateTranslate_l2p(sphere.getCenter());
							Vector const current = collider.rotateTranslate_o2w(sphere.getCenter());
							// Intersect the same extent along the relative path. The
							// engine resets its previous pose on an object warp.
							Vector const initial = before.rotateTranslate_p2l(projectilePosition_w);
							float fraction = -1.f;
							if (!extent_l->intersect(initial, end_o, nullptr, &fraction))
								fraction = -1.f;
							bodies.push_back(collider.getNetworkId());
							step.insert(step.end(), { previous.x, previous.y, previous.z, current.x, current.y,
								current.z, sphere.getRadius(), fraction });
							crossings.push_back({ &collider, fraction,
								fraction >= 0.f ? Vector::linearInterpolate(initial, end_o, fraction) : Vector::zero });
						}
						float time;
						if (extent_l->intersect(start_o, end_o, nullptr, &time))
						{
							if (m_outpostShot > 0 && !captured && (!unswept.body || time < unswept.fraction))
								unswept = { &collider, time, Vector::linearInterpolate(start_o, end_o, time) };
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

			if (m_outpostShot > 0)
			{
				int const pick = OutpostFlightFeed::sweep(*m_owner.getPointer(), m_outpostShot, bodies, step);
				if (m_outpostShot > 0)
				{
					closestObject = unswept.body;
					smallestTime = unswept.fraction;
					collisionPosition_o = unswept.local;
				}
				if (pick >= 0 && static_cast<size_t>(pick) < crossings.size())
				{
					Crossing const & hit = crossings[static_cast<size_t>(pick)];
					// Preserve every earlier native obstruction and the existing
					// PvP, damage, visibility and countermeasure processing.
					if (hit.fraction >= 0.f && hit.fraction <= 1.f && (!closestObject
						|| hit.fraction < smallestTime || (hit.fraction == smallestTime
						&& hit.body->getNetworkId() < closestObject->getNetworkId())))
					{
						closestObject = hit.body;
						smallestTime = hit.fraction;
						collisionPosition_o = hit.local;
					}
				}
			}

			char const * diagnosticObstruction = "none";
			bool assisted = false;
			CreatureObject * const rat = getSelectedPracticeRat();
			TangibleObject * const groundTarget = rat ? rat : getSelectedAtmosphericDefense();
			if (groundTarget && closestObject != groundTarget)
			{
				CollisionProperty const * const collision = groundTarget->getCollisionProperty();
				if (collision)
				{
					Sphere const & localSphere = collision->getBoundingSphere_l();
					// The GCW AT-XT's visible body is centered about four metres above its origin.
					// Use a single inscribed body volume, never the unloaded appearance's 10 m cube.
					bool const atxt = !rat && groundTarget->asCreatureObject() && groundTarget->getObjVars().hasItem("atmosphericPatrol.atxt");
					bool const soldier = !rat && groundTarget->asCreatureObject() && groundTarget->getObjVars().hasItem("atmosphericPatrol.soldier");
					Vector center = atxt ? Vector(0.f, 4.08f, -0.15f) : soldier ? Vector(0.f, 1.f, 0.f) : localSphere.getCenter();
					// Some invasion turrets include the buried foundation in their sphere.
					// Test visibility to the muzzle height, retaining terrain and cover checks.
					GameScriptObject const * const scripts = groundTarget->getScriptObject();
					if (!rat && center.y <= 0.f && scripts && scripts->hasScript("systems.gcw.gcw_turret") &&
						!scripts->hasScript("faction_perk.hq.defense_object"))
						center.y = 2.5f;
					float const radius = atxt ? 2.95f : soldier ? 1.f : localSphere.getRadius();
					Sphere const sphere(groundTarget->rotateTranslate_o2w(center), radius);
					Vector point;
					float time;
					if (findGroundContact(projectilePosition_w, projectilePath, sphere, rat ? cs_ratAimTolerance : 0.f, point, time) &&
						(!closestObject || time < smallestTime) &&
						groundShotPathClear(isBeam ? projectilePosition_w : m_shotOrigin_w, point, *m_owner.getPointer(), *groundTarget, &diagnosticObstruction) &&
						groundShotPathClear(point, sphere.getCenter(), *m_owner.getPointer(), *groundTarget, &diagnosticObstruction))
					{
						assisted = true;
						closestObject = groundTarget;
						smallestTime = time;
						collisionPosition_o = groundTarget->rotateTranslate_w2o(point);
					}
					if (m_patrolTrace && !rat && !m_diagnosticDepthReported &&
						(closestObject || (projectilePosition_w + projectilePath - sphere.getCenter()).dot(projectilePath) >= 0.f))
					{
						m_diagnosticDepthReported = true;
						Vector const nearest = sphere.getCenter().findClosestPointOnLineSegment(projectilePosition_w, projectilePosition_w + projectilePath);
						Vector const root = groundTarget->findPosition_w();
						Vector const body = sphere.getCenter();
						REPORT_LOG(true, ("PATROL_DEPTH stamp=%u target=%s weapon=%d offset=%.2f radius=%.2f assisted=%d obstruction=%s "
							"root=%.3f,%.3f,%.3f center=%.3f,%.3f,%.3f nearest=%.3f,%.3f,%.3f\n",
							m_syncStampLong, m_selectedRatId.getValueString().c_str(), m_weaponIndex, (nearest - body).magnitude(), radius,
							assisted, diagnosticObstruction, root.x, root.y, root.z, body.x, body.y, body.z, nearest.x, nearest.y, nearest.z));
					}
				}
			}
			// Enforce terrain obstruction for exact hits on selected creatures too.
			if (groundTarget && groundTarget->asCreatureObject() && closestObject == groundTarget &&
				!groundShotPathClear(isBeam ? projectilePosition_w : m_shotOrigin_w,
					groundTarget->rotateTranslate_o2w(collisionPosition_o), *m_owner.getPointer(), *groundTarget, &diagnosticObstruction))
			{
				logDiagnostic(rat ? "blocked-rat-hit" : "blocked-patrol-hit", closestObject, groundTarget->rotateTranslate_o2w(collisionPosition_o), diagnosticObstruction);
				return false;
			}
			if (m_diagnostic && rat && !m_diagnosticDepthReported && rat->getCollisionProperty())
			{
				Sphere const & local = rat->getCollisionProperty()->getBoundingSphere_l();
				Vector const center = rat->rotateTranslate_o2w(local.getCenter());
				Vector const closest = center.findClosestPointOnLineSegment(projectilePosition_w, projectilePosition_w + projectilePath);
				if (closestObject || (projectilePosition_w + projectilePath - center).dot(projectilePath) >= 0.f)
				{
					m_diagnosticDepthReported = true;
					REPORT_LOG(true, ("RAT_DIAG_SERVER_DEPTH ship=%s target=%s weapon=%d center=(%.3f,%.3f,%.3f) radius=%.3f segmentDistance=%.3f assist=%d obstruction=%s\n",
						m_owner->getNetworkId().getValueString().c_str(),m_selectedRatId.getValueString().c_str(),m_weaponIndex,
						center.x,center.y,center.z,local.getRadius(),(closest-center).magnitude(),assisted,diagnosticObstruction));
					logDiagnostic("at-target-depth", closestObject, closest, diagnosticObstruction);
				}
			}


			if (!isBeam && m_owner.getPointer() && m_owner->getObjVars().hasItem("outpost.motion.M442") &&
				MissileManager::recordOutpostFlak(*m_owner.getPointer(), m_weaponIndex, projectilePosition_w,
					projectilePath, projectileSize, m_length, m_speed, elapsedTime, closestObject ? smallestTime : 1.0f, m_duration))
				return false;

			if (closestObject)
			{
				logDiagnostic(assisted ? "assisted-hit" : "exact-hit", closestObject, closestObject->rotateTranslate_o2w(collisionPosition_o), diagnosticObstruction);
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

			if (m_duration <= 0.f || isBeam)
				logDiagnostic("no-object-hit", nullptr, projectilePosition_w + projectilePath, diagnosticObstruction);
			return m_duration > 0.0f;
		}

		// ----------------------------------------------------------------------

		void logDiagnostic(char const * phase, Object const * hit, Vector const & point, char const * obstruction) const
		{
			if (m_patrolTrace)
				REPORT_LOG(true, ("PATROL_RESULT stamp=%u phase=%s ship=%s target=%s weapon=%d contact=%s obstruction=%s\n",
					m_syncStampLong, phase, m_owner->getNetworkId().getValueString().c_str(), m_selectedRatId.getValueString().c_str(),
					m_weaponIndex, hit ? hit->getNetworkId().getValueString().c_str() : "none", obstruction));
			if (!m_diagnostic) return;
			// Terrain is observed separately; this probe does not alter collision behavior.
			CollisionInfo terrainHit;
			TerrainObject const * terrain = TerrainObject::getConstInstance();
			bool const terrainBlocked = terrain && terrain->collide(m_shotOrigin_w, point, terrainHit);
			REPORT_LOG(true, ("RAT_DIAG_SERVER_RESULT phase=%s ship=%s target=%s weapon=%d hit=%s point=(%.3f,%.3f,%.3f) obstruction=%s terrainToPoint=%d\n",
				phase,m_owner->getNetworkId().getValueString().c_str(),m_selectedRatId.getValueString().c_str(),m_weaponIndex,
				hit ? hit->getNetworkId().getValueString().c_str() : "none",point.x,point.y,point.z,obstruction,terrainBlocked));
		}

		TangibleObject * getSelectedGroundTarget() const
		{
			ShipObject const * const ship = m_owner.getPointer();
			if (!ship || m_fromAutoTurret || ServerWorld::isSpaceScene() || !ship->isPlayerShip() ||
				m_weaponIndex < 0 || m_weaponIndex >= ShipChassisSlotType::cms_numWeaponIndices ||
				ship->isMissile(m_weaponIndex) || ship->isCountermeasure(m_weaponIndex) ||
				!ship->getObjVars().hasItem("atmosphericFlight.active") || m_selectedRatId == NetworkId::cms_invalid)
				return nullptr;
			Object * const object = NetworkIdManager::getObjectById(m_selectedRatId);
			ServerObject * const serverObject = object ? object->asServerObject() : nullptr;
			return serverObject ? serverObject->asTangibleObject() : nullptr;
		}

		// Some installed turrets have a bounding sphere but no intersectable extent.
		TangibleObject * getSelectedAtmosphericDefense() const
		{
			TangibleObject * const turret = getSelectedGroundTarget();
			if (!turret || !turret->hasCondition(cs_atmosphericHqTurret) || !turret->isInWorld() ||
				!turret->isInWorldCell() || turret->getKill() || turret->isInvulnerable() ||
				m_owner->findPosition_w().magnitudeBetween(turret->findPosition_w()) > 500.f)
				return nullptr;
			CollisionProperty const * const collision = turret->getCollisionProperty();
			if (CreatureObject const * const patrol = turret->asCreatureObject())
			{
				// Ordinary NPCs, mounts and players must never inherit the installation fallback.
				if ((!patrol->getObjVars().hasItem("atmosphericPatrol.walker") &&
					!patrol->getObjVars().hasItem("atmosphericPatrol.soldier")) || patrol->isPlayerControlled() ||
					patrol->isDead() || patrol->isIncapacitated() || patrol->getMasterId() != NetworkId::cms_invalid ||
					PvpInternal::isPet(*patrol))
					return nullptr;
				return collision ? turret : nullptr;
			}
			return collision && !collision->getExtent_l() ? turret : nullptr;
		}

		CreatureObject * getSelectedPracticeRat() const
		{
			ShipObject const * const ship = m_owner.getPointer();
			TangibleObject * const selected = getSelectedGroundTarget();
			CreatureObject * const rat = selected ? selected->asCreatureObject() : nullptr;
			if (!rat || !rat->isInWorld() || !rat->isInWorldCell() || rat->isPlayerControlled() ||
				rat->isDead() || rat->isIncapacitated() || !rat->hasCondition(cs_ratTargetCondition) ||
				rat->hasCondition(TangibleObject::C_invulnerable) || rat->getMasterId() != NetworkId::cms_invalid ||
				PvpInternal::isPet(*rat) || rat->getObjVars().hasItem("storytellerid") ||
				ship->findPosition_w().magnitudeBetween(rat->findPosition_w()) > 500.0f)
				return nullptr;
			// The script still independently validates type, PvP, speed and weapon.
			return rat;
		}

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
			ServerObject * damageTarget = &target;
			CreatureObject * const collidedCreature = target.asCreatureObject();
			if (collidedCreature && !collidedCreature->isPlayerControlled())
			{
				CreatureObject * const rider = collidedCreature->getPrimaryMountingRider();
				if (rider && rider->isPlayerControlled())
					damageTarget = rider;
			}
			ShipObject * const targetShip = damageTarget->asShipObject();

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
						IGNORE_RETURN(damageTarget->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HIT, params));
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
					params.addParam(damageTarget->getNetworkId());
					params.addParam(m_weaponIndex);
					params.addParam(actualComponentHit);
					IGNORE_RETURN(actorShip->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HITTING, params));
				}
			}
		}

		// ----------------------------------------------------------------------

		ShipObject * getOwner()
		{
			return m_owner.getPointer();
		}

	private:

		bool m_diagnostic;
		bool m_patrolTrace;
		uint32 m_syncStampLong;
		bool m_diagnosticDepthReported;
		Watcher<ShipObject> m_owner;
		NetworkId m_selectedRatId;
		Vector m_shotOrigin_w;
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
		int m_outpostShot = 0;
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

void ProjectileManager::create(Client const *gunnerClient, ShipObject &owner, int weaponIndex, int const projectileIndex, int const targetedComponent, float const startDeltaTime, Transform const & transform_p, float const length, float const speed, float const duration, bool const fromAutoTurret, uint32 syncStampLong)
{
	bool const isBeam = owner.isBeamWeapon(weaponIndex);

	ServerObject const * const character = gunnerClient ? gunnerClient->getCharacterObject() : nullptr;
	CreatureObject const * const gunner = character ? character->asCreatureObject() : nullptr;
	NetworkId const selectedRatId = gunner && !fromAutoTurret && !ServerWorld::isSpaceScene() ? gunner->getLookAtTarget() : NetworkId::cms_invalid;
	bool const pilotShot = gunner && !isBeam && !fromAutoTurret && gunner == owner.getPilot() && !owner.isTurret(weaponIndex);
	Projectile const projectile(owner, weaponIndex, projectileIndex, targetedComponent, startDeltaTime, transform_p.getPosition_p(), transform_p.getLocalFrameK_p(), length, speed, duration, fromAutoTurret, isBeam, pilotShot, selectedRatId, syncStampLong);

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
	OutpostFlightFeed::update();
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
					// A latched beam must stop when the enrolled wing drive locks.
					// Recheck only the interlock, without charging another shot.
					else if (shipObject->prepareOutpostFlight(weaponIndex))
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
