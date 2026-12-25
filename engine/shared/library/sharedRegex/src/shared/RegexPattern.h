#ifndef INCLUDED_RegexPattern_H
#define INCLUDED_RegexPattern_H

#include <string>
#ifdef SWG_USE_PCRE2
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#else
#include <pcre.h>
#endif

// Both the name filters and template compiler match byte strings. Neither
// consumes captures. Keep mutable match data local to the caller so the same
// compiled rules can be searched concurrently.
class RegexPattern
{
public:
	RegexPattern() = default;
	~RegexPattern();
	RegexPattern(RegexPattern const &) = delete;
	RegexPattern &operator=(RegexPattern const &) = delete;

	bool compile(char const *expression, std::string &error);
	void clear();
	bool isValid() const { return m_code != nullptr; }

	class Matcher
	{
	public:
		Matcher();
		~Matcher();
		Matcher(Matcher const &) = delete;
		Matcher &operator=(Matcher const &) = delete;

		// A nonnegative result includes a match with truncated captures.
		// -1 means no match. Lower values are library errors.
		int match(RegexPattern const &pattern, std::string const &subject);

	private:
#ifdef SWG_USE_PCRE2
		pcre2_match_data *m_data;
#else
		int m_data[3];
#endif
	};

private:
#ifdef SWG_USE_PCRE2
	pcre2_code *m_code = nullptr;
#else
	pcre *m_code = nullptr;
#endif
};

#endif
