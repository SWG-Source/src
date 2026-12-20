#ifndef INCLUDED_PostgresAuctionName_H
#define INCLUDED_PostgresAuctionName_H

#include "Unicode.h"
#include <algorithm>

// Auction::getItemAuctionName separates the name and quantity with NUL.
// PostgreSQL text cannot store NUL. Use the tab separator understood by
// CommoditiesMarketNamespace::convertSeparatorToNull and by import_oracle.py.
namespace PostgresAuctionName
{
	inline Unicode::String encode(Unicode::String name)
	{
		std::replace(name.begin(), name.end(), '\0', '\t');
		return name;
	}

	inline Unicode::String decode(Unicode::String name)
	{
		std::replace(name.begin(), name.end(), '\t', '\0');
		return name;
	}
}

#endif
