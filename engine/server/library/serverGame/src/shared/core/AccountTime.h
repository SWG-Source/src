#ifndef INCLUDED_AccountTime_H
#define INCLUDED_AccountTime_H

#include <climits>

// Raw platform values stay intact across GameServer handoffs. Resolve policy
// only at the point of use, never by feeding effective days back into a transfer.
namespace AccountTime
{
	struct Days
	{
		unsigned int account;
		unsigned int entitled;
		unsigned int sinceLogin;
		unsigned int entitledSinceLogin;

		bool meetsMinimum(unsigned int minimum) const { return entitled >= minimum; }
		unsigned int titleYears() const { return account / 365u; }
	};

	// -1 is an internal sentinel. Configuration accepts only nonnegative days.
	inline bool parseDays(char const * value, int & result)
	{
		if (!value || !*value)
			return false;
		int days = 0;
		for (; *value; ++value)
		{
			if (*value < '0' || *value > '9')
				return false;
			int const digit = *value - '0';
			if (days > (INT_MAX - digit) / 10)
				return false;
			days = days * 10 + digit;
		}
		result = days;
		return true;
	}

	struct Policy
	{
		int fixedAccount;
		int fixedEntitled;
		int debugDays;

		bool hasOverride() const
		{
			return debugDays >= 0 || fixedAccount >= 0 || fixedEntitled >= 0;
		}

		Days resolve(Days raw, int minimumEntitled, int buddyPoints, float bonusRate) const
		{
			if (minimumEntitled > 0 && raw.entitled < static_cast<unsigned int>(minimumEntitled))
				raw.entitled = static_cast<unsigned int>(minimumEntitled);
			if (buddyPoints > 0 && bonusRate > 0)
			{
				double const bonus = static_cast<double>(buddyPoints) * bonusRate;
				raw.entitled += bonus >= UINT_MAX - raw.entitled
					? UINT_MAX - raw.entitled : static_cast<unsigned int>(bonus);
			}
			if (fixedAccount >= 0)
				raw.account = static_cast<unsigned int>(fixedAccount);
			if (fixedEntitled >= 0)
				raw.entitled = static_cast<unsigned int>(fixedEntitled);
			if (debugDays >= 0)
				raw.account = raw.entitled = static_cast<unsigned int>(debugDays);
			return raw;
		}
	};
}

#endif
