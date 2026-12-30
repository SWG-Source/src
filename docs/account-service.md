# Optional account service

Build LoginServer and ConnectionServer together. In a private server config loaded by both processes, use the same section and replace the placeholders before starting either process.

```ini
[AccountService]
enabled=true
endpoint=https://accounts.example.org
galaxy=kuat
apiKey=<GAME_KEY from the account deployment>
```

Keep the key out of client files, version control and shared diagnostics. Use the generated GAME_KEY, never an import, discovery or audit key. The endpoint is an HTTP(S) origin without a path, query or credentials. Use HTTPS outside isolated development. Galaxy names use 1 to 64 lowercase ASCII letters, digits, underscores or hyphens.

- For standalone operation omit the section and leave the development variables unset. A section containing just enabled=false explicitly disables integration even if older environment settings remain. Restart both processes together after changes.
- Leave authenticationMode unset for normal deployments. The experimental required setting needs HTTPS, SWG_DATAGRAM_DRIVER and installed player drivers on both servers. It refuses login through external authentication or passthrough. The native adapter is limited to an isolated development profile. See [secure Win64 transport](secure-win64-transport.md).
- An enabled section requires all three settings. Invalid settings or combining it with validateStationKey=true stop startup. The legacy session provider still works when the service is off.
- With LoginServer.externalAuthURL configured, the existing external provider authenticates the player. LoginServer skips passthrough. ConnectionServer still requires an existing matching account for time lookup when the service is enabled. Import the mappings first.
- Without external authentication, enabling the section requests passthrough resolution before issuing a token. The account API must separately allow passthrough for this galaxy. This only supports unverified development accounts. It does not authenticate players. Rejected or unavailable resolution or time lookup prevents game entry. An outage never switches to standalone login.

Without a section, the development adapter still reads SWG_ACCOUNT_TIME_URL, SWG_ACCOUNT_GALAXY and SWG_ACCOUNT_GAME_KEY. SWG_ACCOUNT_PROVISIONING=passthrough opts LoginServer into provisioning in this older mode. Native settings never merge with environment settings.

The account API controls provisioning policy and the Station ID scheme. See the swg-accounts README for setup. Audit delivery is independent of the game server connection.

Run the standalone configuration and outage checks on Linux with libcurl development headers.

```sh
g++ -std=c++17 tests/regression/AccountServiceConfigTest.cpp engine/server/application/ConnectionServer/src/shared/AccountTimeApi.cpp -lcurl -o /tmp/swg-account-config
/tmp/swg-account-config
```

## Managed sessions

Use the matching accounts API with [AccountService] enabled. Upgrade the API before the native server. POST /admit replaces the old time-only request on the native configuration path. With limits disabled it returns the same four day counts. With limits enabled it additionally reserves a session. This is independent of the external authentication endpoint. Keep the game credential server-side.

The API controls the optional eight-character cap per galaxy and four-online cap across galaxies. All participating galaxies must use the same service. Configure live player reads before enabling creation. Keep current galaxy and login database limits consistent with the desired cap. Existing lower limits still apply. Do not enable or disable limits mid-session. See the accounts README for deployment settings.

Build tests/regression/AccountSessionTest.cpp with the same C++17 and libcurl flags as the configuration test. Supply SWG_ACCOUNT_GAME_KEY through the environment and pass the disposable API origin as the only argument. The test requires a synthetic account 42 named pilot, seven characters in a disposable live roster for kuat, default caps enabled and no other sessions. Never point the test at a running galaxy.

For full server QA, connect four distinct characters in sequence with the Win64 client, including one on a second galaxy. Confirm another connection or a duplicate character cannot evict a current player. Disconnect one character and reconnect it. Exercise creation at seven and eight characters, verify logout and stale reservation expiry, then repeat with limits off. Keep staff reservations disabled pending verified staff identities.

## Player sign-in

On a portal-enabled installation, keep the existing externalAuthURL empty to use the account-service path. Operators must first verify and link a player's permanent Station ID. The player signs into /player with the configured OpenID Connect provider, selects Get game code and enters the existing game login name and that one-time code in the password field. Never type the provider password into the game. The adapter sends only the designated game-code format to /resolve, using X-SWG-Game-Code. A rejected code cannot fall back to passthrough. Keep all connection settings and headers private and use HTTPS outside isolated development.

The existing legacy external provider retains precedence. It continues to receive the normal login input when enabled. Staff identities and reserved names remain outside player provisioning. See the account service README and tests/Identity.ps1 for the disposable browser-to-C++ integration test using tests/regression/AccountGameCodeTest.cpp. No provider configuration belongs in the game client.

See the [Phase 2 Win64 transport and login design](secure-win64-transport.md) for the proposed opt-in protocol. The isolated native login section describes the implemented development settings.
