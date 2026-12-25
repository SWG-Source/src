#include "sharedRegex/RegexPattern.h"

#include <cstdlib>
#include <iostream>

namespace
{
	void check(bool ok, char const *description)
	{
		if (!ok)
		{
			std::cerr << "Failed: " << description << '\n';
			std::exit(1);
		}
	}
}

int main()
{
	RegexPattern pattern;
	RegexPattern::Matcher matcher;
	std::string error;
	check(!pattern.isValid(), "empty pattern");
	check(pattern.compile("^(foo|bar)([a-z]+)\\2$", error), "compile captures");
	check(matcher.match(pattern, "foobazbaz") >= 0, "backreference with truncated captures");
	check(matcher.match(pattern, "foobaz") == -1, "nonmatching backreference");
	check(matcher.match(pattern, "xfoobazbaz") == -1, "anchored match");

	check(!pattern.compile("(", error) && !error.empty(), "invalid expression reports an error");
	check(!pattern.isValid() && matcher.match(pattern, "foobazbaz") < -1, "failed recompile discards old code");
	check(pattern.compile("a.b", error) && error.empty(), "successful recompile clears error");
	check(matcher.match(pattern, std::string("abca\0b", 6)) >= 0, "explicit subject length");
	check(pattern.compile(".*", error) && matcher.match(pattern, "") >= 0, "empty template name");
	pattern.clear();
	pattern.clear();
	check(!pattern.isValid(), "repeated cleanup");
	std::cout << "Regex tests passed\n";
	return 0;
}
