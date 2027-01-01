#ifndef INCLUDED_OutpostFlightState_H
#define INCLUDED_OutpostFlightState_H

#include "sharedMath/Transform.h"
#include "sharedMath/Vector.h"
#include <cmath>
#include <string>

// One ephemeral envelope on the authoritative hull. No replicated selector,
// component edit or second physics model is needed.
struct OutpostFlightState
{
	OutpostFlightState() :
		anchor(), frame(0), elapsed(0.f), speed(0.f), turn(0.f),
		current(false), foils(false), steering(false), interruptions(1), restartTurn(true), busy(false),
		foilEntry(), turnEntry()
	{
	}

	Transform anchor;
	uint32 frame;
	float elapsed;
	float speed;
	float turn;
	bool current;
	bool foils;
	bool steering;
	// Bit 0 loses all drive progress. Bit n+1 loses continuity of slot n.
	int interruptions;
	bool restartTurn;
	bool busy;
	std::string foilEntry;
	std::string turnEntry;

	static bool finite(Vector const &v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	static bool limit(Vector &v, float maximum)
	{
		float const magnitude = v.magnitude();
		if (!std::isfinite(magnitude) || !(maximum > 0.f))
		{
			v = Vector::zero;
			return true;
		}
		if (magnitude <= maximum)
			return false;
		v *= maximum / magnitude;
		return true;
	}

	void constrain(Transform &pose, Vector &velocity) const
	{
		if (!finite(pose.getPosition_p()) || !finite(velocity) || !finite(pose.getLocalFrameK_p())
			|| !finite(pose.getLocalFrameJ_p()) || !finite(pose.getLocalFrameI_p()))
		{
			pose = anchor;
			velocity = Vector::zero;
			return;
		}
		if (foils)
		{
			limit(velocity, speed);
			Vector step = pose.getPosition_p() - anchor.getPosition_p();
			if (limit(step, speed * elapsed))
				pose.setPosition_p(anchor.getPosition_p() + step);
		}
		if (!steering)
			return;

		// Clamp the absolute forward direction once against the original
		// frame. Yaw and pitch cannot each spend the whole angular budget.
		Vector const from = anchor.getLocalFrameK_p();
		Vector const requested = pose.getLocalFrameK_p();
		float const cosine = from.dot(requested);
		Vector tangent = requested - from * cosine;
		float const angle = std::atan2(tangent.magnitude(), cosine);
		float const budget = turn * elapsed;
		if (angle <= budget)
			return;
		if (!tangent.normalize())
			tangent = anchor.getLocalFrameI_p();
		Vector forward = from * std::cos(budget) + tangent * std::sin(budget);
		if (!forward.normalize())
			forward = from;
		Vector right = pose.getLocalFrameJ_p().cross(forward);
		if (!right.normalize())
		{
			right = Vector::perpendicular(forward);
			IGNORE_RETURN(right.normalize());
		}
		Vector const localVelocity = pose.rotate_p2l(velocity);
		pose.setLocalFrameIJK_p(right, forward.cross(right), forward);
		velocity = pose.rotate_l2p(localVelocity);
	}
};

#endif
