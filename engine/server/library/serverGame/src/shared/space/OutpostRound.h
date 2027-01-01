#ifndef INCLUDED_OutpostRound_H
#define INCLUDED_OutpostRound_H

#include "serverGame/ShipObject.h"
#include "serverScript/GameScriptObject.h"
#include "serverScript/JavaLibrary.h"
#include "serverScript/ScriptParameters.h"
#include "sharedMath/Vector.h"
#include "sharedObject/NetworkIdManager.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// The projectile owner supplies the actual finite bolt sweep, clipped by
// its first world contact. Time runs from the beginning of the active frame.
struct OutpostShot
{
	Vector start;
	Vector axis;
	double speed;
	double length;
	double radius;
	double seconds;
	double available;
};

struct OutpostRound
{
	struct Guard
	{
		int weapon;
		int rangeCm;
		int lifetime;
	};
	struct Contact
	{
		int elapsedMs;
		Vector point;
	};
	typedef std::map<NetworkId, Guard> Guards;
	typedef std::map<NetworkId, Contact> Contacts;
	Guards guards;
	Contacts contacts;
	NetworkId controller;
	std::string serial;
	std::string epoch;
	long long launched = 0;
	unsigned long frame = 0;
	bool prepared = false;
	bool registered = false;
	bool seeker = false;
	bool locked = false;
	bool blocked = false;
	bool lost = false;
	bool committed = false;
	bool dispatched = false;
	int sample = 0;
	int lifetime = 0;
	int from = 0;
	int through = 0;
	int closed = -1;
	int impact = -1;
	double obstacle = std::numeric_limits<double>::infinity();
	long long elapsed = 0;
	int event = -1;
	int outcome = 0;
	float speed = 0.f;
	Vector start;
	Vector nose;
	Vector forward;
	Vector lastTarget;
	Vector segment;
};

namespace OutpostGunnery
{
	inline long long epoch()
	{
		using namespace std::chrono;
		return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
	}

	inline bool finite(Vector const & v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	inline ShipObject * ship(NetworkId const & id)
	{
		Object * const object = NetworkIdManager::getObjectById(id);
		ServerObject * const server = object ? object->asServerObject() : nullptr;
		if (!server || !server->isAuthoritative() || server->getKill() ||
			server->isBeingDestroyed() || !server->isInWorld())
			return nullptr;
		return server->asShipObject();
	}

	inline bool enrolled(ServerObject const & owner, bool seeker)
	{
		GameScriptObject const * const scripts = owner.getScriptObject();
		return owner.isAuthoritative() && scripts &&
			owner.getObjVars().hasItem(seeker ? "outpost.motion.M432" : "outpost.motion.M442") &&
			scripts->hasScript(seeker ? "outpost.motion.seeker" : "outpost.motion.flak");
	}

	// runScript supplies self implicitly. All reply arrays begin zeroed and
	// are copied out by the production ScriptParams i*[ form. A generic
	// continue result, missing function or VM reset cannot grant an action.
	inline bool call(ShipObject const & owner, bool seeker, char const * handler,
		char const * signature, ScriptParams & params)
	{
		JavaLibrary * const java = JavaLibrary::instance();
		if (!java || !enrolled(owner, seeker) || !GameScriptObject::isScriptingEnabled()
			|| GameScriptObject::isScriptingPaused() || !owner.getScriptObject()->hasFunction(handler))
			return false;
		int const result = java->runScript(owner.getNetworkId(), seeker ? "outpost.motion.seeker"
			: "outpost.motion.flak", handler, signature, params);
		if (result != SCRIPT_CONTINUE)
			return false;
		std::vector<int> const & reply = params.getIntArrayParam(0);
		return reply.size() == 4 && reply.front() == (seeker ? 432 : 442);
	}

	inline void address(ScriptParams & params, std::vector<int> const & reply,
		OutpostRound const & round, int missile, NetworkId const & source, NetworkId const & target)
	{
		params.addParam(reply);
		params.addParam(round.serial.c_str());
		params.addParam(round.epoch.c_str());
		params.addParam(missile);
		params.addParam(source);
		params.addParam(target);
	}

	inline int contactMs(OutpostRound const & round, double instant)
	{
		// Quantise both sides once at the closing server millisecond.
		return std::max(round.closed + 1, std::min(round.through, static_cast<int>(std::ceil(instant))));
	}

	// A moving sphere hits the finite bolt's cylinder or either end cap.
	// Derive the entry time from relative velocity, never from two swept
	// lines that happen to cross at different times.
	inline double sphereEntry(Vector const & p, Vector const & v, double radius)
	{
		double const c = p.dot(p) - radius * radius;
		if (c <= 0.0) return 0.0;
		double const a = v.dot(v), b = p.dot(v), d = b * b - a * c;
		if (!(a > 0.0) || !(b < 0.0) || !(d >= 0.0)) return std::numeric_limits<double>::infinity();
		return c / (-b + std::sqrt(d));
	}

	inline double boltEntry(Vector const & p, Vector const & v, OutpostShot const & shot)
	{
		// The native launch capsule in Missile::fire has a one metre radius.
		double const radius = 1.0 + shot.radius;
		double best = std::min(sphereEntry(p, v, radius), sphereEntry(p - shot.axis *
			static_cast<float>(shot.length), v, radius));
		float const axial = p.dot(shot.axis), rate = v.dot(shot.axis);
		double const wall = sphereEntry(p - shot.axis * axial, v - shot.axis * rate, radius);
		if (std::isfinite(wall) && axial + wall * rate >= 0.0 && axial + wall * rate <= shot.length)
			best = std::min(best, wall);
		return best;
	}
}
#endif
