# Veteran time on the Phase 1 branch

This change consumes the existing four time fields from ConnectionServer. It does not create accounts, backfill dates or change the network protocol. Without a provider the passthrough path still supplies zero. Choosing a fixed age gives every account the same configured value until the operator changes it. It is not an accruing clock.

## Configure all GameServers consistently

Use the [GameServer] section in linux/localOptions.cfg. For a staging galaxy with a one-year account title and 90-day reward eligibility, use the following settings.

```ini
[GameServer]
veteranDebugTriggerAll=false
veteranDebugEnableOverrideAccountAge=false
veteranAccountAgeDays=365
veteranEntitledDays=90
```

The two numeric keys are independent. Omit either key to use the incoming value for that metric. Zero is a real override. A negative, malformed or out-of-range value fails startup. The two since-login fields remain unchanged. Titles follow the existing title update schedule. No claim history is rewritten.

Check the effective configuration before deploying. The previous sample enabled trigger-all and put 9999 in a Boolean debug switch. Trigger-all skips date, flag and character checks. Upgrading code alone does not remove an existing override in an operator's configuration. The new sample disables both debug switches and leaves fixed ages commented out. On passthrough this makes age-gated rewards unavailable unless entitlement comes from a configured source or bonus.

## Calculation and diagnostics

1. Start with raw total and entitled days. Apply the legacy minEntitledTime floor, then the positive buddy-point bonus to entitlement. The floor previously applied only in the script API. Review any non-default floor before rollout.
2. Apply fixed account and entitlement days independently. Fixed entitlement is exact, including when a bonus is present.
3. On a test galaxy, enable veteranDebugEnableOverrideAccountAge to allow the privileged veteran setOverrideAccountAge command. A number sets both values in memory. Use clear to return to configuration. Zero no longer means clear. A process restart also clears the runtime value.
4. Use veteran getRewardInfo with a player object ID to compare raw and effective days and check both debug flags. The existing per-creature _testVeteran script fixtures still override dictionary values only. Remove them before comparing results.

## Verification

From the src root, run the isolated policy test with assertions enabled.

```sh
g++ -std=c++17 -Wall -Wextra -Werror -pedantic tests/regression/AccountTimeTest.cpp -o /tmp/swg-account-time
/tmp/swg-account-time
```

Before rollout, build the complete Linux server and use a disposable galaxy with a normal gameplay account. Keep trigger-all disabled. Compare diagnostics, script results and actual reward choices at 0, 89, 90 and 365 days. At 365 account days and 89 entitled days verify the one-year title and absence of a 90-day reward. Raise only entitlement to 90 and verify the reward becomes available if other conditions pass. Claim once, transfer planets and restart. Confirm no new claim, no duplicate bonus and no change to fixed ages. Repeat without overrides using known upstream time values.

Local tracking needs a confirmed gameplay entry event. TaskVerifyCharacter also handles character transfers. Do not count a verification request as successful play.
