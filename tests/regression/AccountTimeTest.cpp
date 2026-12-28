#include "../../engine/server/library/serverGame/src/shared/core/AccountTime.h"
#include <cassert>
#include <iostream>

int main()
{
	using namespace AccountTime;
	int value = -1;
	assert(parseDays("0", value) && value == 0);
	assert(parseDays("2147483647", value) && value == INT_MAX);
	for (char const * invalid : {"", " ", "-1", "+1", "1.5", "3d", "2147483648", "99999999999999"})
		assert(!parseDays(invalid, value) && value == INT_MAX);
	assert(!parseDays(nullptr, value));

	Days const source = {365, 89, 7, 3};
	Policy policy = {-1, -1, -1};
	assert(!policy.hasOverride());
	Days result = policy.resolve(source, -1, 0, 0);
	assert(result.titleYears() == 1 && !result.meetsMinimum(90));
	assert(result.entitled == 89 && result.meetsMinimum(89));
	assert(result.sinceLogin == 7 && result.entitledSinceLogin == 3);
	assert(policy.resolve(source, 90, 0, 0).meetsMinimum(90));
	assert(policy.resolve(source, -1, 4, 7.5f).entitled == 119);
	assert(policy.resolve(source, -1, 4, 7.5f).entitled == 119 && source.entitled == 89);
	assert(policy.resolve(source, -1, -1, 7.5f).entitled == 89);
	assert(policy.resolve(source, -1, INT_MAX, 7.5f).entitled == UINT_MAX);

	policy.fixedEntitled = 90;
	assert(policy.hasOverride());
	result = policy.resolve(source, 120, 4, 7.5f);
	assert(result.entitled == 90 && result.meetsMinimum(90) && !result.meetsMinimum(91));
	assert(result.account == 365 && result.titleYears() == 1);
	policy.fixedAccount = 364;
	assert(policy.resolve(source, -1, 0, 0).titleYears() == 0);
	policy.debugDays = 0;
	result = policy.resolve(source, 120, 4, 7.5f);
	assert(result.account == 0 && result.entitled == 0 && result.meetsMinimum(0));
	assert(!result.meetsMinimum(1) && result.sinceLogin == 7 && result.entitledSinceLogin == 3);
	policy.debugDays = -1;
	assert(policy.resolve(source, -1, 0, 0).entitled == 90);
	policy.fixedEntitled = -1;
	policy.fixedAccount = 0;
	result = policy.resolve(source, -1, 0, 0);
	assert(result.entitled == 89 && result.account == 0);
	policy.fixedEntitled = 0;
	assert(policy.resolve(source, 90, 4, 7.5f).entitled == 0);
	std::cout << "Account time regression checks passed\n";
}
