// ======================================================================
//
// Missile.cpp
// copyright (c) 2004 Sony Online Entertainment
//
// ======================================================================

#include "serverGame/FirstServerGame.h"
#include "serverGame/Missile.h"
#include "OutpostRound.h"
#include "sharedNetworkMessages/GenericValueTypeMessage.h"
#include "sharedFoundation/NetworkIdArchive.h"
#include "sharedMathArchive/VectorArchive.h"
#include <iomanip>
#include <locale>

#include "UnicodeUtils.h"
#include "serverGame/Chat.h"
#include "serverGame/ConfigServerGame.h"
#include "serverGame/ConnectionServerConnection.h"
#include "serverGame/MissileManager.h"
#include "serverGame/ObjectIdManager.h"
#include "serverGame/ServerObject.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipObject.h"
#include "serverNetworkMessages/GameConnectionServerMessages.h"
#include "serverScript/GameScriptObject.h"
#include "serverScript/ScriptParameters.h"
#include "serverUtility/ServerClock.h"
#include "sharedCollision/CollisionProperty.h"
#include "sharedCollision/CollisionWorld.h"
#include "sharedCollision/Extent.h"
#include "sharedCollision/SpatialDatabase.h"
#include "sharedMath/MultiShape.h"
#include "sharedLog/Log.h"
#include "sharedNetworkMessages/CreateMissileMessage.h"
#include "sharedNetworkMessages/UpdateMissileMessage.h"
#include "sharedObject/CellProperty.h"
#include "sharedObject/NetworkIdManager.h"

// ======================================================================

int Missile::ms_nextMissileId=1;

// ======================================================================

Missile::Missile(const NetworkId &sourcePlayer, const NetworkId &sourceShip, int weaponIndex, int missileType, const NetworkId &target, ShipChassisSlotType::Type targetedComponent) :
		m_round(nullptr),
		m_missileId(ms_nextMissileId++),
		m_sourceShip(sourceShip),
		m_sourcePlayer(sourcePlayer),
		m_targetShip(target),
		m_impactTime(0),
		m_state(MS_None),
		m_weaponIndex(weaponIndex),
		m_missileType(missileType),
		m_targetedComponent(targetedComponent),
		m_fireTime(0)
{
}

// ----------------------------------------------------------------------

Missile::~Missile()
{
	delete m_round;
}

// ----------------------------------------------------------------------

bool Missile::fire()
{
	if (m_state != MS_None)
		return false;

	m_state=MS_Launched;
	
	ServerObject *sourceServerObject = getSourceServerObject();
	ServerObject *targetServerObject = getTargetServerObject();

	if (sourceServerObject && targetServerObject)
	{
		Vector sourceLocation = sourceServerObject->getPosition_w();
		Vector targetLocation = targetServerObject->getPosition_w();

		float distance = (sourceLocation - targetLocation).magnitude();

		// check cone of fire
		if(distance > 0.0f)
		{

			Vector firingAngle = targetLocation - sourceLocation;

			Vector shipForwardEnd = sourceLocation + (sourceServerObject->getObjectFrameK_w() * 100.0f); // Arbitrarily scale this vector out a few meters.
			Vector shipForwardVec = shipForwardEnd - sourceLocation;

			float dotProd = shipForwardVec.dot(firingAngle);
			float shipForwardLength = shipForwardVec.magnitude();
			float firingAngleLength = firingAngle.magnitude();

			float finalAngle = acos(dotProd / (shipForwardLength * firingAngleLength));

			float const firingRadius = convertDegreesToRadians(MissileManager::getInstance().getTargetAcquisitionAngle(m_missileType));

			if(finalAngle > firingRadius)
			{
				// People trying to mess with the shared data table, fail this launch.
				m_state = MS_Miss;
				return false;
			}
		}


		// Compute time  TODO:  adjustments based on quality of missile
		float totalTime = distance / MissileManager::getInstance().getSpeedByMissileType(m_missileType);
		totalTime = std::max(totalTime, MissileManager::getInstance().getMinTimeByMissileType(m_missileType));

		// The stock ETA remains available to the existing ship scripts. It is
		// never used as the position or contact time of a reviewed flight.
		if (ServerWorld::isSpaceScene() && (sourceServerObject->getObjVars().hasItem("outpost.motion.M432")
			|| MissileManager::getInstance().m_guardsByHull.count(m_targetShip) != 0))
		{
			m_fireTime = ServerClock::getInstance().getGameTimeSeconds();
			if (!std::isfinite(totalTime) || totalTime < 0.f) return false;
			m_impactTime = m_fireTime + static_cast<uint32>(totalTime);
			if (!beginOutpost(totalTime, *sourceServerObject, *targetServerObject)) return false;
			if (m_round) sendOutpost();
		}

		// tell clients about the missile
		CreateMissileMessage const createMissileMessage(m_missileId, m_sourceShip, m_targetShip, sourceLocation, targetLocation, static_cast<int>(totalTime), m_missileType, m_weaponIndex, m_targetedComponent);
		sendToAllObservers(createMissileMessage);

		// check for out-of-range
		if (totalTime > MissileManager::getInstance().getMaxTimeByMissileType(m_missileType))
		{
			totalTime = MissileManager::getInstance().getMaxTimeByMissileType(m_missileType);
			m_state=MS_Miss;
		}

		// check for obstacles that would block getting a lock
		{
			Capsule const missileCapsule_w(sourceLocation, targetLocation, 1.0f);
			ColliderList collidedWith;
			CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals), CellProperty::getWorldCellProperty(), true, missileCapsule_w, collidedWith);
			for (ColliderList::const_iterator i = collidedWith.begin(); i != collidedWith.end(); ++i)
			{
				Object const * const collider = &(NON_NULL(*i)->getOwner());
				if (collider != sourceServerObject && collider != targetServerObject)
					destroy();
			}
		}
				
		// Schedule the missile
		m_fireTime=ServerClock::getInstance().getGameTimeSeconds();
		m_impactTime=m_fireTime + static_cast<uint32>(totalTime);
		if (m_round)
		{
			MissileManager & manager = MissileManager::getInstance();
			manager.m_rounds.insert(m_missileId);
			manager.m_roundsChanged = true;
		}
		else
			MissileManager::getInstance().scheduleMissile(m_missileId, m_impactTime);

		// Run the missile script on the source ship, to do die rolls for success, etc.
		// This script may call functions to make the missile lock, miss, etc.  If it does
		// nothing, the missile will continue towards the target but can still be countermeasured.
		if (m_state==MS_Launched)
		{
			ScriptParams params;
			params.addParam(m_missileId);
			params.addParam(m_weaponIndex);
			params.addParam(static_cast<int>(m_missileType));
			params.addParam(m_sourcePlayer);
			params.addParam(m_targetShip);
			params.addParam(m_targetedComponent);
			IGNORE_RETURN (sourceServerObject->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_FIRED_MISSILE, params));
		}

		// Let the ship object react to the missile
		if (m_state==MS_Launched) //lint !e774 (not always true because the triggers above could change it)
		{
			if (targetServerObject->asShipObject())
				targetServerObject->asShipObject()->onTargetedByMissile(m_missileId);
		}
		
		// Warn the target about the missile, so that AIs can react, etc.
		if (m_state==MS_Launched) //lint !e774 (not always true because the triggers above could change it)
		{
			ScriptParams params;
			params.addParam(m_missileId);
			params.addParam(m_weaponIndex);
			params.addParam(static_cast<int>(m_missileType));
			params.addParam(m_sourceShip);
			params.addParam(m_sourcePlayer);
			params.addParam(m_targetedComponent);
			IGNORE_RETURN (targetServerObject->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_TARGETED_BY_MISSILE, params));
		}
	}
	else
		WARNING_STRICT_FATAL(true,("Missile %i was fired from object %s to object %s, but one or both of these objects did not exist at the time the missile was fired.  Both of these objects should exist when the missile is fired (although they can go away later).",m_missileId, m_sourceShip.getValueString().c_str(), m_targetShip.getValueString().c_str()));

	return true;
}

// ----------------------------------------------------------------------

bool Missile::impactTarget()
{
	bool dispatched = false;
	ServerObject * const source = getSourceServerObject();
	ServerObject * const target = safe_cast<ServerObject *>(NetworkIdManager::getObjectById(m_targetShip));
	if (source && target && !target->getKill())
	{
		ShipObject * const sourceShip = source->asShipObject();
		ShipObject * const targetShip = target->asShipObject();
		bool const atmosphericPlayerPvp =
			sourceShip && targetShip &&
			!ServerWorld::isSpaceScene() &&
			sourceShip->isPlayerShip() &&
			targetShip->isPlayerShip() &&
			(sourceShip->getObjVars().hasItem("atmosphericFlight.active") || targetShip->getObjVars().hasItem("atmosphericFlight.active"));
		if (sourceShip && targetShip && Pvp::canAttack(*sourceShip, *targetShip) &&
			(!atmosphericPlayerPvp || ConfigServerGame::getAtmosphericFlightPvpEnabled()))
		{
			ScriptParams params;
			params.addParam(m_sourceShip);
			params.addParam(m_weaponIndex);
			params.addParam(true);
			params.addParam(static_cast<int>(m_missileType));
			params.addParam(m_targetedComponent);
			params.addParam(false);
			params.addParam(0.0f);
			params.addParam(0.0f);
			params.addParam(0.0f);
			if (m_round && (!target->getScriptObject() || !GameScriptObject::isScriptingEnabled()
				|| GameScriptObject::isScriptingPaused() || !target->getScriptObject()->hasFunction("OnShipWasHit")))
				return false;
			IGNORE_RETURN(target->getScriptObject()->trigAllScripts(Scripting::TRIG_SHIP_HIT, params));
			dispatched = true;
		}
	}

	if (m_round && !dispatched) return false;
	// Notify the clients
	UpdateMissileMessage const updateMissileMessage(m_missileId, NetworkId::cms_invalid, 0, UpdateMissileMessage::UT_hit);
	sendToAllObservers(updateMissileMessage);
	return dispatched;
}

// ----------------------------------------------------------------------

/**
 * Flag the missile for destruction due to miss/failed skill check/etc. and notify the clients.
 */
void Missile::destroy()
{
	UpdateMissileMessage const updateMissileMessage(m_missileId, NetworkId::cms_invalid, 0, UpdateMissileMessage::UT_miss);
	sendToAllObservers(updateMissileMessage);
	m_state=MS_Kill;
}

// ----------------------------------------------------------------------

/**
 * Countermeasure a missile and notify the clients.
 * @param ship The ship that launched the countermeasure.  If cms_invalid, the
 * ship targetted by the missile is assumed.
 */
void Missile::countermeasure(NetworkId const & ship, int const countermeasureType)
{
	UpdateMissileMessage const updateMissileMessage(m_missileId, ship!=NetworkId::cms_invalid ? ship : static_cast<NetworkId>(m_targetShip), countermeasureType, UpdateMissileMessage::UT_countermeasured);
	sendToAllObservers(updateMissileMessage);
	m_state=MS_Kill;
}

// ----------------------------------------------------------------------

/**
 * Launch a countermeasure that does not succeed at destroying a missile.
 */
void Missile::launchFailedCountermeasure(ServerObject const & ship, int const missileId, int const countermeasureType)
{
	UpdateMissileMessage const updateMissileMessage(missileId, ship.getNetworkId(), countermeasureType, UpdateMissileMessage::UT_countermeasureFailed);
	sendToAllObservers(ship, updateMissileMessage);
}

// ----------------------------------------------------------------------

/**
 * Update the missiles status as needed.
 *
 * If the missile will need another update, it should call
 * MissileManager::scheduleUpdate().  Note that the missile might get
 * another update() called before that time in some circumstances, so it should
 * always check the effectiveTime.
 *
 * @param effectiveTime The time (ServerClock) for the purpose of the update.
 * @return true if the missile is still active, false if it should be deleted.
 */
bool Missile::update(uint32 effectiveTime)
{
	if (m_round) return true; // Only the complete physical interval can release this round.
	bool result=true;
	
	switch (m_state)
	{
		case MS_None:
		{
			break;
		}
 
		case MS_Launched:
		{
			if (effectiveTime >= m_impactTime)
			{
				IGNORE_RETURN(impactTarget());
				result=false;
			}
			break;
		}

		case MS_Miss:
		{
			if (effectiveTime >= m_impactTime)
			{
				destroy();
				result=false;
			}
			break;
		}
		
		case MS_Kill:
		{
			// missile is already dead
			result=false;
		}
	}

	return result;
}

// ----------------------------------------------------------------------

ServerObject * Missile::getSourceServerObject() const
{
	Object *sourceObject = m_sourceShip.getObject();
	if (sourceObject)
		return sourceObject->asServerObject();
	else
		return nullptr;
}

// ----------------------------------------------------------------------

ServerObject * Missile::getTargetServerObject() const
{
	Object *targetObject = m_targetShip.getObject();
	if (targetObject)
		return targetObject->asServerObject();
	else
		return nullptr;
}

// ----------------------------------------------------------------------

/**
 * Send a network message to all clients observing this missile
 */
void Missile::sendToAllObservers(GameNetworkMessage const & message) const
{
	ServerObject * const targetAsServerObject = getTargetServerObject();
	if (targetAsServerObject)
	{
		sendToAllObservers(*targetAsServerObject, message);
	}
}
	
// ----------------------------------------------------------------------

/**
 * Send a network message to all clients observing an object
 */
void Missile::sendToAllObservers(ServerObject const & object, GameNetworkMessage const & message)
{
	typedef std::map<ConnectionServerConnection *, std::vector<NetworkId> > DistributionList;
	DistributionList distributionList;

	{
		typedef std::set<Client *> ObserverList;
		ObserverList const & observers = object.getObservers();
		for (ObserverList::const_iterator iter = observers.begin(); iter != observers.end(); ++iter)
		{
			NetworkId const & characterObjectId = (*iter)->getCharacterObjectId();
			distributionList[(*iter)->getConnection()].push_back(characterObjectId);
		}
	}
		
	for (DistributionList::const_iterator iter = distributionList.begin(); iter != distributionList.end(); ++iter)
	{
		GameClientMessage const gameClientMessage(iter->second, true, message);
		iter->first->send(gameClientMessage, true);
	}
}

// ----------------------------------------------------------------------

int Missile::getTimeSinceFired() const
{
	return static_cast<int>(ServerClock::getInstance().getGameTimeSeconds() - m_fireTime);
}

// ======================================================================

namespace
{
	bool eligibleEnemy(ShipObject const * source, ShipObject const * target)
	{
		return source && target && source != target && Pvp::canAttack(*source, *target);
	}

	bool eligibleGuard(ShipObject const * ship, ShipObject const * source, ShipObject const * target, int range)
	{
		return ship && source && target && ship != source && ship != target && range > 0
			&& OutpostGunnery::enrolled(*ship, false) && Pvp::canAttack(*ship, *source)
			&& !Pvp::canAttack(*ship, *target)
			&& (ship->getPosition_w() - target->getPosition_w()).magnitude() <= static_cast<double>(range) / 100.0;
	}

	// Stock space colliders supply actual extents. Query the physical
	// broad phase first, then intersect in each object's own frame.
	double cover(Vector const & from, Vector const & to, ShipObject const & source, ShipObject const & target)
	{
		if (!CollisionWorld::getDatabase()) return 0.0;
		ColliderList candidates;
		Capsule const path(from, to, 1.f);
		CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals),
			CellProperty::getWorldCellProperty(), true, path, candidates);
		double first = std::numeric_limits<double>::infinity();
		for (auto const * physical : candidates)
		{
			if (!physical) return 0.0;
			Object const & owner = physical->getOwner();
			if (&owner == &source || &owner == &target) continue;
			BaseExtent const * const extent = physical->getExtent_l();
			if (!extent) return 0.0;
			float time = 0.f;
			if (extent->intersect(owner.rotateTranslate_w2o(from), owner.rotateTranslate_w2o(to), nullptr, &time))
			{
				if (!std::isfinite(time)) return 0.0;
				first = std::min(first, static_cast<double>(clamp(0.f, time, 1.f)));
			}
		}
		return first;
	}
}

bool Missile::beginOutpost(float totalTime, ServerObject & source, ServerObject & target)
{
	MissileManager & manager = MissileManager::getInstance();
	bool selected = source.getObjVars().hasItem("outpost.motion.M432");
	ShipObject * const launcher = OutpostGunnery::ship(m_sourceShip);
	ShipObject * const victim = OutpostGunnery::ship(m_targetShip);
	if (totalTime > manager.getMaxTimeByMissileType(m_missileType))
		return true; // Stock range failure cannot cause damage.
	// Consult the signed launcher before restricting targets. Unrelated
	// stations on the same hull keep their native targeting rules.
	if (selected)
	{
		std::vector<int> const reply(4);
		ScriptParams params;
		params.addParam(reply);
		params.addParam(m_weaponIndex);
		if (!launcher || !OutpostGunnery::call(*launcher, true, "outpostSeekerSlot", "i*[i", params))
			return false;
		selected = params.getIntArrayParam(0)[1] == 1;
	}
	if (!eligibleEnemy(launcher, victim)) return !selected;
	OutpostRound flight;
	flight.nose = source.getPosition_w();
	flight.lastTarget = target.getPosition_w();
	flight.forward = flight.lastTarget - flight.nose;
	flight.speed = manager.getSpeedByMissileType(m_missileType);
	double const maxMs = static_cast<double>(manager.getMaxTimeByMissileType(m_missileType)) * 1000.0;
	if (!OutpostGunnery::finite(flight.nose) || !OutpostGunnery::finite(flight.forward)
		|| !flight.forward.normalize() || !std::isfinite(flight.speed) || !(flight.speed > 0.f)
		|| !(maxMs >= 1.0 && maxMs <= std::numeric_limits<int>::max()))
		return !selected;
	flight.lifetime = static_cast<int>(maxMs);
	flight.launched = OutpostGunnery::epoch();
	flight.epoch = std::to_string(flight.launched);
	// Serial order does not depend on the stock missile ID surviving a restart.
	static long long serial = 0;
	serial = std::max(serial + 1, flight.launched * 1000LL);
	flight.serial = std::to_string(serial);
	if (selected)
	{
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, flight, m_missileId, m_sourceShip, m_targetShip);
		params.addParam(m_sourcePlayer);
		params.addParam(m_weaponIndex);
		params.addParam(m_missileType);
		if (!OutpostGunnery::call(*launcher, true, "outpostSeekerBegin", "i*[ssiOOOii", params)) return false;
		std::vector<int> const & result = params.getIntArrayParam(0);
		if (result[1] != 1 || result[2] <= 0 || result[3] < 2) return false;
		flight.seeker = true;
		flight.lifetime = std::min(flight.lifetime, result[2]);
		flight.sample = result[3];
	}
	// Capture enrolled defenders before the first interval. New registrations
	// never acquire a missile already in flight. Lowest eligible identity is
	// the one coordinator for this launch, regardless of later shot order.
	// Callbacks may change the registry. Copy only this hull's defenders.
	auto const watch = manager.m_guardsByHull.find(m_targetShip);
	MissileManager::Guards const registered = watch == manager.m_guardsByHull.end()
		? MissileManager::Guards() : watch->second;
	for (auto const & guard : registered)
	{
		if (guard.second.first != m_targetShip) continue;
		ShipObject * const defender = OutpostGunnery::ship(guard.first);
		if (!eligibleGuard(defender, launcher, victim, guard.second.second.second)) continue;
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, flight, m_missileId, m_sourceShip, m_targetShip);
		params.addParam(guard.second.second.first);
		params.addParam(guard.second.second.second);
		bool const coordinating = flight.guards.empty();
		params.addParam(coordinating);
		if (!OutpostGunnery::call(*defender, false, "outpostFlakWatch", "i*[ssiOOiib", params)) continue;
		std::vector<int> const & result = params.getIntArrayParam(0);
		if (result[1] <= 0 || result[2] != (coordinating ? 1 : 0)) continue;
		if (coordinating)
		{
			flight.controller = guard.first;
			flight.registered = true;
			flight.lifetime = std::min(flight.lifetime, result[1]);
		}
		OutpostRound::Guard const seat = {guard.second.second.first, guard.second.second.second, result[1]};
		flight.guards.insert(std::make_pair(guard.first, seat));
	}
	if (flight.seeker || flight.registered) m_round = new OutpostRound(flight);
	return true;
}

void Missile::sendOutpost() const
{
	ServerObject * const victim = getTargetServerObject();
	if (!m_round || !victim) return;
	typedef std::pair<int, NetworkId> Address;
	typedef std::pair<Vector, Vector> Pose;
	typedef std::pair<int, std::pair<int, int> > Timing;
	typedef std::pair<Address, std::pair<uint32, std::pair<Pose, Timing> > > Picture;
	typedef std::map<ConnectionServerConnection *, std::vector<NetworkId> > Recipients;
	Recipients watchers;
	for (Client * viewer : victim->getObservers())
		if (viewer && viewer->getConnection())
			watchers[viewer->getConnection()].push_back(viewer->getCharacterObjectId());
	long long const age = std::max(0LL, OutpostGunnery::epoch() - m_round->launched - m_round->through);
	int const lease = static_cast<int>(std::max(0LL, m_round->sample - age));
	int const remaining = static_cast<int>(std::max(0LL, m_round->lifetime - m_round->through - age));
	Timing const time(m_round->seeker ? (m_round->locked ? 1 : 0) : 2, std::make_pair(lease, remaining));
	for (auto const & audience : watchers)
	{
		Picture const picture(Address(m_missileId, m_targetShip), std::make_pair(audience.first->getSyncStampLong(),
			std::make_pair(Pose(m_round->nose, m_round->forward), time)));
		GenericValueTypeMessage<Picture> const sample("OutpostMissileV1", picture);
		GameClientMessage const packet(audience.second, true, sample);
		audience.first->send(packet, true);
	}
}

void Missile::prepareOutpost(unsigned long frame, long long epoch)
{
	OutpostRound & f = *m_round;
	f.prepared = true;
	f.frame = frame;
	f.contacts.clear();
	f.from = f.through;
	f.elapsed = epoch - f.launched;
	f.start = f.nose;
	f.segment = Vector::zero;
	if (m_state != MS_Launched) return;
	ShipObject * const source = OutpostGunnery::ship(m_sourceShip);
	ShipObject * const target = OutpostGunnery::ship(m_targetShip);
	if (!eligibleEnemy(source, target) || f.elapsed < f.from || !ServerWorld::isSpaceScene()
		|| !target->getCollisionProperty() || !target->getCollisionProperty()->getExtent_l()
		|| !OutpostGunnery::finite(target->getPosition_w()))
	{
		f.lost = true;
		return;
	}
	f.through = static_cast<int>(std::min(f.elapsed, static_cast<long long>(f.lifetime)));
	int const span = f.through - f.from;
	if (span <= 0) return;
	// Integrate the approved server speed from the previous physical nose.
	// A stale lock, an obstructed line or a missing sample gives no turn.
	Vector const destination = target->getPosition_w();
	bool const visibleBefore = !std::isfinite(cover(f.start, destination, *source, *target));
	bool mayTurn = visibleBefore && !f.seeker;
	if (visibleBefore && f.seeker && f.locked && span < f.sample)
	{
		// Validate the starting nose before committing to a turn. A loss
		// of range or detection must not borrow the previous heading fix.
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
		params.addParam(f.start.x);
		params.addParam(f.start.y);
		params.addParam(f.start.z);
		params.addParam(f.from);
		if (!OutpostGunnery::call(*source, true, "outpostSeekerSteer", "i*[ssiOOfffi", params))
		{
			f.locked = false;
			f.lost = true;
			return;
		}
		mayTurn = params.getIntArrayParam(0)[1] == 1;
	}
	if (mayTurn)
	{
		Vector toward = destination - f.start;
		if (toward.normalize()) f.forward = toward;
	}
	f.segment = f.forward * (f.speed * static_cast<float>(span) / 1000.f);
	Vector const end = f.start + f.segment;
	if (!OutpostGunnery::finite(end))
	{
		f.lost = true;
		return;
	}
	double const solid = cover(f.start, end, *source, *target);
	f.obstacle = f.from + span * solid;
	// Translate against the two observed hull locations over this interval.
	// Keep the current hull orientation and exact native collision extent.
	Vector const relativeStart = f.start + (destination - f.lastTarget);
	float time = 0.f;
	bool const crossed = target->getCollisionProperty()->getExtent_l()->intersect(
		target->rotateTranslate_w2o(relativeStart), target->rotateTranslate_w2o(end), nullptr, &time);
	if (crossed && (!std::isfinite(time) || time < 0.f || time > 1.f))
	{
		f.lost = true;
		return;
	}
	bool const hit = crossed && time < solid;
	f.blocked = !hit && std::isfinite(solid);
	f.nose = hit ? f.start + f.segment * time : (f.blocked ? f.start + f.segment * static_cast<float>(solid) : end);
	// The whole interval still belongs to flak arbitration. A terminal
	// contact uses the actual crossing time for the seeker's lock lease.
	int const sampleAt = hit ? OutpostGunnery::contactMs(f, f.from + static_cast<double>(time) * span) : f.through;
	int lockAt = -1;
	if (f.seeker)
	{
		bool const clear = visibleBefore && !f.blocked && (!f.locked || mayTurn)
			&& !std::isfinite(cover(f.nose, destination, *source, *target));
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
		params.addParam(f.nose.x);
		params.addParam(f.nose.y);
		params.addParam(f.nose.z);
		params.addParam(clear);
		params.addParam(sampleAt);
		if (!OutpostGunnery::call(*source, true, "outpostSeekerSample", "i*[ssiOOfffbi", params))
		{
			f.locked = false;
			f.lost = true;
			return;
		}
		lockAt = params.getIntArrayParam(0)[2];
		f.locked = clear && params.getIntArrayParam(0)[1] == 1 && lockAt > 0 && lockAt <= sampleAt;
	}
	if (hit)
	{
		if (!f.seeker || (f.locked && lockAt <= sampleAt)) f.impact = sampleAt;
		else
		{
			f.blocked = true;
			f.obstacle = f.from + static_cast<double>(time) * span;
		}
	}
	f.lastTarget = destination;
}

bool Missile::contactOutpost(ShipObject & owner, OutpostShot const & shot, double & instant) const
{
	if (!m_round || m_state != MS_Launched || !m_round->registered) return false;
	OutpostRound const & f = *m_round;
	OutpostRound::Guards::const_iterator const seat = f.guards.find(owner.getNetworkId());
	double const dt = (f.through - f.from) * 0.001;
	if (seat == f.guards.end() || !f.prepared || f.lost || dt <= 0.0) return false;
	double const boltStart = f.elapsed * 0.001 - shot.seconds;
	double const common = std::max(f.from * 0.001, boltStart);
	double const last = std::min(f.through * 0.001, boltStart + shot.available);
	if (last < common) return false;
	Vector const v = f.segment * static_cast<float>(1.0 / dt);
	Vector const rocket = f.start + v * static_cast<float>(common - f.from * 0.001);
	Vector const boltRate = shot.axis * static_cast<float>(shot.speed);
	Vector const bolt = shot.start + boltRate * static_cast<float>(common - boltStart);
	double const time = common + OutpostGunnery::boltEntry(rocket - bolt, v - boltRate, shot);
	if (!(time <= last)) return false;
	instant = time * 1000.0;
	int const at = OutpostGunnery::contactMs(f, instant);
	return instant < f.obstacle && (!f.blocked || at < OutpostGunnery::contactMs(f, f.obstacle))
		&& at < f.lifetime && at < seat->second.lifetime
		&& (f.impact < 0 || at <= f.impact);
}

bool Missile::acceptOutpost(ShipObject & owner, int slot, double instant)
{
	OutpostRound & f = *m_round;
	NetworkId const & id = owner.getNetworkId();
	OutpostRound::Guards::const_iterator const seat = f.guards.find(id);
	if (seat == f.guards.end() || slot != seat->second.weapon ||
		!eligibleGuard(&owner, OutpostGunnery::ship(m_sourceShip), OutpostGunnery::ship(m_targetShip), seat->second.rangeCm))
		return false;
	int const at = OutpostGunnery::contactMs(f, instant);
	float const fraction = static_cast<float>((instant - f.from) / (f.through - f.from));
	Vector const point = f.start + f.segment * clamp(0.f, fraction, 1.f);
	std::vector<int> const reply(4);
	ScriptParams params;
	OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
	params.addParam(slot);
	params.addParam(seat->second.rangeCm);
	params.addParam(at);
	params.addParam(point.x);
	params.addParam(point.y);
	params.addParam(point.z);
	if (!OutpostGunnery::call(owner, false, "outpostFlakContact", "i*[ssiOOiiifff", params))
		return false;
	auto const prior = f.contacts.find(id);
	if (prior == f.contacts.end() || at < prior->second.elapsedMs)
	{
		OutpostRound::Contact const contact = {at, point};
		f.contacts[id] = contact;
	}
	return true;
}

bool Missile::closeOutpost()
{
	OutpostRound & f = *m_round;
	f.prepared = false;
	if (m_state != MS_Launched)
	{
		if (m_state != MS_Kill) destroy();
		return false;
	}
	ShipObject * const source = OutpostGunnery::ship(m_sourceShip);
	ShipObject * const target = OutpostGunnery::ship(m_targetShip);
	if (f.lost || f.committed || !eligibleEnemy(source, target))
	{
		f.outcome = -1;
		destroy();
		return false;
	}
	if (f.from == f.through) return true;
	bool const terminal = f.blocked || f.impact >= 0 || f.through >= f.lifetime || !f.contacts.empty();
	if (!terminal)
	{
		f.closed = f.through;
		sendOutpost();
		return true;
	}

	// Reduce the complete interval, independently of projectile iteration
	// order. Earliest millisecond wins, then flak, then the lowest hull ID.
	f.committed = true;
	int const horizon = f.blocked ? OutpostGunnery::contactMs(f, f.obstacle) : f.lifetime;
	f.event = f.impact >= 0 && f.impact < horizon ? f.impact : horizon;
	f.outcome = f.event == f.impact && f.impact < horizon ? 1 : 3;
	std::ostringstream facts;
	facts.imbue(std::locale::classic());
	facts << std::setprecision(std::numeric_limits<float>::max_digits10);
	NetworkId winner = NetworkId::cms_invalid;
	for (auto const & candidate : f.contacts)
	{
		auto const & contact = candidate.second;
		if (contact.elapsedMs >= horizon) continue;
		facts << candidate.first.getValueString() << ',' << contact.elapsedMs << ',' << contact.point.x << ','
			<< contact.point.y << ',' << contact.point.z << '\n';
		if (contact.elapsedMs < f.event || (contact.elapsedMs == f.event && f.outcome != 2))
		{
			f.event = contact.elapsedMs;
			f.outcome = 2;
			f.nose = contact.point;
			winner = candidate.first;
		}
	}
	sendOutpost();
	if (f.registered)
	{
		ShipObject * const controller = OutpostGunnery::ship(f.controller);
		std::string const evidence = facts.str();
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
		params.addParam(f.through);
		params.addParam(f.impact);
		params.addParam(horizon);
		params.addParam(evidence.c_str());
		params.addParam(winner);
		if (!controller || !OutpostGunnery::call(*controller, false, "outpostFlakResolve", "i*[ssiOOiiisO", params)
			|| params.getIntArrayParam(0)[1] != f.outcome || params.getIntArrayParam(0)[2] != f.event
			|| (f.outcome != 1 && m_state != MS_Kill))
		{
			f.outcome = -1;
			if (m_state != MS_Kill) destroy();
			return false;
		}
	}
	if (f.outcome == 1)
	{
		f.dispatched = m_state == MS_Launched && (!f.seeker || f.locked) && impactTarget();
		if (!f.dispatched)
		{
			f.outcome = -1;
			if (m_state != MS_Kill) destroy();
		}
	}
	else if (m_state != MS_Kill) destroy();
	return false;
}

void Missile::retireOutpost()
{
	OutpostRound const & f = *m_round;
	ShipObject * const source = OutpostGunnery::ship(m_sourceShip);
	if (f.seeker && source)
	{
		std::vector<int> const reply(4);
		ScriptParams params;
		OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
		IGNORE_RETURN(OutpostGunnery::call(*source, true, "outpostSeekerRetire", "i*[ssiOO", params));
	}
	if (!f.registered) return;
	ShipObject * const controller = OutpostGunnery::ship(f.controller);
	if (!controller) return;
	std::string const retired = std::to_string(OutpostGunnery::epoch());
	std::vector<int> const reply(4);
	ScriptParams params;
	OutpostGunnery::address(params, reply, f, m_missileId, m_sourceShip, m_targetShip);
	params.addParam(f.outcome);
	params.addParam(f.event);
	params.addParam(f.dispatched);
	params.addParam(retired.c_str());
	if (!OutpostGunnery::call(*controller, false, "outpostFlakRemoved", "i*[ssiOOiibs", params))
		LOG("Outpost", ("M442 unresolved retirement %s missile %i", f.serial.c_str(), m_missileId));
}
