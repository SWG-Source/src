#include "PostgresStatement.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace
{
	// All additional OUT arguments are trailing. The allocator also returns
	// the actual count through its first (IN OUT) argument.
	struct Signature
	{
		char const *name;
		size_t trailingOutputs;
		bool returnsFirstInput;
	};
	Signature const signatures[] = {
		{"loader_get_version_number", 2, false},
		{"loader_locate_structure", 4, false},
		{"loader_verify_character", 8, false},
		{"login_register_new_cluster", 1, false},
		{"admin_restore_character", 3, false},
		{"objectidmanager_get_ids", 2, true}
	};

	bool identifier(std::string const &s)
	{
		return !s.empty() && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos;
	}
}

bool DB::PostgresStatement::prepare(std::string const &source, size_t bindCount, bool cursor)
{
	inputs.clear();
	outputs.clear();
	sql.clear();

	// Native statements (including maintenance SQL) already use $1, $2, ...
	if (source.compare(0, 6, "begin ") != 0)
	{
		sql = source;
		for (size_t i = 0; i < bindCount; ++i)
			inputs.push_back(i);
		return !sql.empty();
	}

	// The generated and hand-written SWG queries share a single call form:
	// begin [:result :=] [owner.]package.routine[(:arg, ...)]; end;
	// A cursor binds result columns, whereas a scalar result occupies the
	// first bind slot. Never interpolate values or execute procedural blocks.
	std::string call = source.substr(6);
	call.erase(std::remove_if(call.begin(), call.end(), [](unsigned char c) { return std::isspace(c); }), call.end());
	if (call.size() <= 5 || call.compare(call.size()-5, 5, ";end;") != 0)
		return false;
	call.resize(call.size()-5);
	size_t slot = 0;
	if (call.front() == ':')
	{
		size_t const assign = call.find(":=");
		if (assign == std::string::npos || !identifier(call.substr(1, assign-1)))
			return false;
		call.erase(0, assign+2);
		if (!cursor)
			outputs.push_back(slot++);
	}

	size_t const open = call.find('(');
	std::string name = call.substr(0, open);
	size_t const dot = name.rfind('.');
	if (dot == std::string::npos)
		return false;
	name[dot] = '_';
	std::string owner;
	size_t const qualifier = name.find('.');
	if (qualifier != std::string::npos)
	{
		owner = name.substr(0, qualifier);
		if (!identifier(owner))
			return false;
		owner += '.';
		name.erase(0, qualifier+1);
	}
	if (!identifier(name))
		return false;
	size_t trailingOutputs = 0;
	for (Signature const &signature : signatures)
		if (name == signature.name)
		{
			trailingOutputs = signature.trailingOutputs;
			if (signature.returnsFirstInput)
				outputs.push_back(slot);
		}
	if (bindCount < slot + trailingOutputs)
		return false;

	sql = "select * from " + owner + name + "(";
	if (open != std::string::npos)
	{
		if (call.back() != ')')
			return false;
		std::istringstream args(call.substr(open+1, call.size()-open-2));
		std::string arg;
		bool first = true;
		while (std::getline(args, arg, ','))
		{
			if (!arg.empty() && arg[0] == ':' && identifier(arg.substr(1)))
			{
				if (slot >= bindCount)
					return false;
				if (slot >= bindCount - trailingOutputs)
				{
					outputs.push_back(slot++);
					continue;
				}
				inputs.push_back(slot++);
				arg = "$" + std::to_string(inputs.size());
			}
			else if (arg.empty() || arg.find_first_not_of("0123456789") != std::string::npos)
				return false;
			if (!first)
				sql += ", ";
			sql += arg;
			first = false;
		}
	}
	sql += ")";
	return slot == bindCount;
}
