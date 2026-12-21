// Record displacement between accepted positions, not distance accumulated along a path.
#ifndef INCLUDED_RareLootMovement_H
#define INCLUDED_RareLootMovement_H

#include "sharedMath/Vector.h"
#include "sharedFoundation/NetworkId.h"
#include <deque>

class RareLootMovement
{
public:
	RareLootMovement() : m_points(), m_frame(), m_end(), m_lastPublished(-1) {}

	void rebase()
	{
		// A transfer must not create a qualifying pair or revoke a completed one.
		m_points.clear();
	}

	int record(Vector const & start, Vector const & end, Vector const & requested, NetworkId const & frame, int now)
	{
		if (now < m_lastPublished)
			m_lastPublished = -1;
		if (!m_points.empty() && (frame != m_frame || distanceSquared(m_end, start) > 0 || now < m_points.back().time))
			rebase();

		while (!m_points.empty() && now - m_points.front().time > 300)
			m_points.pop_front();

		float const actual = distanceSquared(start, end);
		float const intended = distanceSquared(start, requested);
		if (actual == 0)
			return -1;
		// The requested step must cover the applied displacement in its
		// direction. Allow a shortened step, never a push or a reversal.
		if (actual > intended || distanceSquared(end, requested) > intended - actual)
		{
			rebase();
			return -1;
		}

		m_frame = frame;
		m_end = end;
		m_points.push_back(Point(start, now));

		// The *earlier* endpoint determines expiry. A step after standing
		// still starts now, even if the previous input was minutes ago.
		int result = -1;
		for (std::deque<Point>::const_reverse_iterator it = m_points.rbegin(); it != m_points.rend(); ++it)
		{
			if (it->time <= m_lastPublished)
				break;

			if (distanceSquared(it->position, end) >= 1.0f && distanceSquared(it->position, requested) >= 1.0f)
			{
				result = m_lastPublished = it->time;
				break;
			}
		}

		while (!m_points.empty() && m_points.front().time <= m_lastPublished)
			m_points.pop_front();
		return result;
	}

private:
	struct Point
	{
		Point(Vector const & p, int t) : position(p), time(t) {}
		Vector position;
		int time;
	};

	static float distanceSquared(Vector const & a, Vector const & b)
	{
		float const x = a.x - b.x;
		float const z = a.z - b.z;
		return x * x + z * z;
	}

	std::deque<Point> m_points;
	NetworkId m_frame;
	Vector m_end;
	int m_lastPublished;
};

#endif
