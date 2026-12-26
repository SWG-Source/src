// ======================================================================
//
// DBBindableUnicode.cpp
// copyright (c) 2001 Sony Online Entertainment
//
// ======================================================================

#include "sharedDatabaseInterface/FirstSharedDatabaseInterface.h"
#include "sharedDatabaseInterface/DbBindableUnicode.h"
#ifdef DBLIBRARY_POSTGRESQL
#include "PgText.h"
#endif

// ======================================================================

std::string DB::BindableUnicodeBase::outputValue() const
{
	if (isNull())
		return "NULL";
	return '"' + std::string(m_buffer, static_cast<size_t>(indicator)) + '"';
}

// ======================================================================

// The legacy helpers convert one UTF-16 code unit at a time (CESU-8 for a
// surrogate pair). PostgreSQL and the importer use standard four-byte UTF-8.
// Keep OCI and the game's network/archive representation unchanged.
std::string DB::BindableUnicodeBase::toDatabase(Unicode::String const &value)
{
#ifdef DBLIBRARY_POSTGRESQL
	std::string result;
	result.reserve(value.size());
	for (size_t i = 0; i < value.size(); ++i)
	{
		unsigned cp = value[i];
		if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < value.size() &&
		    value[i + 1] >= 0xdc00 && value[i + 1] <= 0xdfff)
			cp = 0x10000 + ((cp - 0xd800) << 10) + (value[++i] - 0xdc00);
		if (cp < 0x80)
			result += static_cast<char>(cp);
		else
		{
			if (cp >= 0x10000)
				result += static_cast<char>(0xf0 | (cp >> 18));
			if (cp >= 0x800)
				result += static_cast<char>((cp >= 0x10000 ? 0x80 : 0xe0) | ((cp >> 12) & 63));
			result += static_cast<char>((cp >= 0x800 ? 0x80 : 0xc0) | ((cp >> 6) & 63));
			result += static_cast<char>(0x80 | (cp & 63));
		}
	}
	return result;
#else
	return Unicode::wideToUTF8(value);
#endif
}

Unicode::String DB::BindableUnicodeBase::fromDatabase(std::string const &value)
{
#ifdef DBLIBRARY_POSTGRESQL
	Unicode::String result;
	result.reserve(value.size());
	for (size_t i = 0; i < value.size();)
	{
		auto const *p = reinterpret_cast<unsigned char const *>(value.data() + i);
		size_t n = PgText::width(p, value.size() - i);
		// A lone UTF-16 surrogate can occur in old game data. PgText
		// preserves its three bytes as escapes, outside valid UTF-8.
		if (!n && value.size() - i >= 3 && *p == 0xed && (p[1] & 0xe0) == 0xa0 && (p[2] & 0xc0) == 0x80)
			n = 3;
		if (n <= 1)
		{
			result += static_cast<Unicode::unicode_char_t>(n || !*p ? *p : 0xfffd);
			++i;
			continue;
		}
		unsigned cp = *p & (0x7f >> n);
		for (size_t j = 1; j < n; ++j)
			cp = (cp << 6) | (p[j] & 63);
		if (n == 4)
		{
			cp -= 0x10000;
			result += static_cast<Unicode::unicode_char_t>(0xd800 + (cp >> 10));
			cp = 0xdc00 + (cp & 1023);
		}
		result += static_cast<Unicode::unicode_char_t>(cp);
		i += n;
	}
	return result;
#else
	return Unicode::utf8ToWide(value);
#endif
}
