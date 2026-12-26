#include "sharedRegex/FirstSharedRegex.h"
#include "sharedRegex/RegexPattern.h"
#include "sharedRegex/RegexServices.h"

#ifdef SWG_USE_PCRE2
namespace
{
	void *allocate(PCRE2_SIZE bytes, void *)
	{
		return RegexServices::allocateMemory(bytes);
	}

	void release(void *pointer, void *)
	{
		RegexServices::freeMemory(pointer);
	}
}
#endif

RegexPattern::~RegexPattern()
{
	clear();
}

void RegexPattern::clear()
{
	if (!m_code)
		return;
#ifdef SWG_USE_PCRE2
	pcre2_code_free(m_code);
#else
	pcre_free(m_code);
#endif
	m_code = nullptr;
}

bool RegexPattern::compile(char const *expression, std::string &error)
{
	clear();
	error.clear();
#ifdef SWG_USE_PCRE2
	// The code retains a copy of the allocator callbacks after compilation.
	pcre2_general_context *general = pcre2_general_context_create(allocate, release, nullptr);
	pcre2_compile_context *context = general ? pcre2_compile_context_create(general) : nullptr;
	pcre2_general_context_free(general);
	if (!context)
	{
		error = "Cannot allocate regex compile context";
		return false;
	}
	int code = 0;
	PCRE2_SIZE offset = 0;
	m_code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(expression), PCRE2_ZERO_TERMINATED, 0, &code, &offset, context);
	pcre2_compile_context_free(context);
	if (!m_code)
	{
		PCRE2_UCHAR message[256];
		if (pcre2_get_error_message(code, message, sizeof(message)) >= 0)
			error = reinterpret_cast<char const *>(message);
		else
			error = "PCRE2 error " + std::to_string(code);
	}
#else
	char const *message = nullptr;
	int offset = 0;
	m_code = pcre_compile(expression, 0, &message, &offset, nullptr);
	if (!m_code)
		error = message;
#endif
	if (!m_code)
		error += " at offset " + std::to_string(offset);
	return isValid();
}

RegexPattern::Matcher::Matcher()
{
#ifdef SWG_USE_PCRE2
	m_data = pcre2_match_data_create(1, nullptr);
#endif
}

RegexPattern::Matcher::~Matcher()
{
#ifdef SWG_USE_PCRE2
	pcre2_match_data_free(m_data);
#endif
}

int RegexPattern::Matcher::match(RegexPattern const &pattern, std::string const &subject)
{
#ifdef SWG_USE_PCRE2
	if (!m_data)
		return PCRE2_ERROR_NOMEMORY;
	if (!pattern.isValid())
		return PCRE2_ERROR_NULL;
	return pcre2_match(pattern.m_code, reinterpret_cast<PCRE2_SPTR>(subject.c_str()), subject.size(), 0, 0, m_data, nullptr);
#else
	if (!pattern.isValid())
		return PCRE_ERROR_NULL;
	return pcre_exec(pattern.m_code, nullptr, subject.c_str(), subject.size(), 0, 0, m_data, 3);
#endif
}
