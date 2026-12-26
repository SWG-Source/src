#ifndef INCLUDED_PgText_H
#define INCLUDED_PgText_H

#include <string>
#include <string_view>

// libpq text values cannot contain NUL, and SWG narrow strings can contain
// non-UTF-8 octets. Reserve U+F0000..U+F00FF (supplementary private use) for
// one byte apiece. A literal character in the reserved range is represented
// by its four escaped bytes. Never expand the PostgreSQL *character* count
// beyond the game's original byte limit. See also import_oracle.py.
namespace DB::PgText
{
	inline void appendByte(std::string &out, unsigned char byte)
	{
		out += "\xf3\xb0";
		out += static_cast<char>(0x80 | (byte >> 6));
		out += static_cast<char>(0x80 | (byte & 63));
	}

	inline bool reserved(unsigned char const *p)
	{
		return p[0] == 0xf3 && p[1] == 0xb0 && p[2] <= 0x83;
	}

	// Length of a nonzero Unicode scalar, or zero for an unrepresentable
	// byte. Check boundaries before looking at continuation bytes.
	inline size_t width(unsigned char const *p, size_t remaining)
	{
		if (*p < 0x80)
			return *p ? 1 : 0;
		if (*p < 0xc2 || *p > 0xf4)
			return 0;
		size_t const n = *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
		if (remaining < n)
			return 0;
		for (size_t i = 1; i < n; ++i)
			if ((p[i] & 0xc0) != 0x80)
				return 0;
		if ((*p == 0xe0 && p[1] < 0xa0) || (*p == 0xed && p[1] >= 0xa0) ||
		    (*p == 0xf0 && p[1] < 0x90) || (*p == 0xf4 && p[1] >= 0x90))
			return 0;
		return n;
	}

	inline std::string encode(std::string_view bytes)
	{
		std::string out;
		out.reserve(bytes.size());
		size_t start = 0;
		for (size_t i = 0; i < bytes.size();)
		{
			auto const *p = reinterpret_cast<unsigned char const *>(bytes.data() + i);
			size_t const n = width(p, bytes.size() - i);
			if (n && (n != 4 || !reserved(p)))
			{
				i += n;
				continue;
			}
			out.append(bytes.data() + start, i - start);
			// Continuation bytes of a literal reserved character are also
			// escaped on the next iterations, never interpreted as new text.
			appendByte(out, *p);
			start = ++i;
		}
		out.append(bytes.substr(start));
		return out;
	}

	inline std::string decode(std::string_view text)
	{
		// The server and libpq both use UTF-8. Decode once, so a literal
		// marker reconstructed from four bytes is never decoded a second time.
		std::string out;
		out.reserve(text.size());
		for (size_t i = 0; i < text.size();)
		{
			auto const *p = reinterpret_cast<unsigned char const *>(text.data() + i);
			if (*p >= 0xf0 && text.size() - i >= 4 && reserved(p))
			{
				out += static_cast<char>(((p[2] & 3) << 6) | (p[3] & 63));
				i += 4;
			}
			else
				out += text[i++];
		}
		return out;
	}
}
#endif
