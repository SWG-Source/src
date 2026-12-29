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
