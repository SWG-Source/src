#ifndef INCLUDED_WaypointTravel_H
#define INCLUDED_WaypointTravel_H

#include "serverGame/ServerObject.h"
#include <ctime>
#include <string>
#include <vector>

namespace WaypointTravel
{
	// Guild and city registries live on their respective authoritative objects.
	// The first change after Thursday 19:00 UTC preserves the closing faction
	// even when the leaderboard timer or its reply runs late. Store one entry
	// per registry, pruned with the rest of waypointRegistry.<id>.
	inline void rememberFaction(ServerObject & master, int id, int previous, int current, int now, bool restoringCity)
	{
		std::string const key = "waypointRegistry." + std::to_string(id) + ".gcwFaction";
		std::vector<int> saved;
		bool const known = master.getObjVars().getItem(key, saved) && saved.size() == 3;

		// City halls restore their persisted alignment on startup. A restore
		// is not a player switch from the temporary, uninitialized Neutral.
		if (restoringCity && known && saved[2] == current)
			return;

		// The Unix epoch was a Thursday. Match waypoint_travel.boundary().
		int const end = now - (now - 19 * 3600) % (7 * 86400);
		int const atClose = known && saved[0] == end ? saved[1] : (restoringCity ? current : previous);
		std::vector<int> const state = {end, atClose, current};
		if (!master.setObjVarItem(key, state))
			WARNING(true, ("Cannot save GCW travel alignment for %s", key.c_str()));
	}
}

#endif
