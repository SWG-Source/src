#ifndef INCLUDED_PostgresStatement_H
#define INCLUDED_PostgresStatement_H

#include <string>
#include <vector>

namespace DB
{
	// Positions in Query::bindParameters(), in the order transmitted to
	// libpq and copied back from a one-row result respectively.
	struct PostgresStatement
	{
		std::string sql;
		std::vector<size_t> inputs;
		std::vector<size_t> outputs;

		bool prepare(std::string const &source, size_t bindCount, bool cursor);
	};
}
#endif
