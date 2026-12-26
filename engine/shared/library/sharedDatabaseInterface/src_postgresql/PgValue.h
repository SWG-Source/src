#ifndef INCLUDED_PgValue_H
#define INCLUDED_PgValue_H

#include <cstdio>
#include <string>

namespace DB
{
	// Preserve double precision across text parameters, including small
	// coordinates that std::to_string would round to zero.
	inline std::string postgresDouble(double value)
	{
		char text[64];
		std::snprintf(text, sizeof(text), "%.17g", value);
		return text;
	}
}
#endif
