# Phase 2 â€¢ Secure Win64 login and gameplay

Isolated developer integration. Win64 reaches both native listeners directly on loopback. The [two-host Docker test](../tests/transport/docker/README.md) also supports direct LAN access to an isolated galaxy. Current operators should use [the existing account configuration](account-service.md). Scope is Win64 and the player-facing listeners on LoginServer and ConnectionServer. Kuat, Win32, server-to-server game links and the existing external authentication adapter remain unchanged.

## Decision

Prototype **MsQuic with QUIC DATAGRAM** on Win64 and Linux x64. Carry each complete SWG UDP datagram in one QUIC DATAGRAM, including the inner handshake, acknowledgements, keepalives and gameplay. Use one reliable, bounded control stream per connection for admission. Keep existing SWG compression, packet sequencing, fragmentation and reliable channels inside the tunnel. QUIC supplies authenticated encryption and congestion control. Test the interaction between its congestion controller and SWG's before adopting it.

| Option | Fit |
| --- | --- |
| QUIC DATAGRAM + control stream | Preserves loss and delivery boundaries. Supports reliable admission on the same authenticated connection. Requires asynchronous integration, MTU checks and performance testing. |
| DTLS 1.3 | Strong alternative if QUIC scheduling or packaging fails. Preserves datagrams. Requires separate reliable admission handling and explicit replay protection configuration. |
| TLS over TCP for all packets | Would impose ordered delivery and retransmission on time-sensitive traffic. Exclude from the first prototype. |
| HTTPS login only | Leaves the galaxy handoff and subsequent game packets outside the protected channel. Insufficient. |

## Compatibility contract

| Operator selection | Client behavior | Server enforcement |
| --- | --- | --- |
| Section absent, disabled, or existing configuration without the new mode | Current Win32 and Win64 behavior, including existing Station and external login options | Existing listeners, ports, packet format and provisioning rules |
| Explicit secure mode | Updated Win64 opens only authenticated connections. Launching directly opens the same browser flow. | Both public game services require secure admission. Reject legacy clients, plaintext and unverified passthrough. |

The private [AccountService] section accepts authenticationMode=required. Omission or legacy retains current behavior. Require enabled integration, HTTPS account endpoint, matching realm policy, certificates and both secure listeners. Reject unknown modes, incomplete configuration and combinations with externalAuthURL, legacy Station validation or passthrough provisioning. Do not silently override another operator's authentication choice. Existing external deployments need no edits. Keep the secure backend optional at build and runtime so legacy installations have no new shared-library dependency. A build without the backend must reject required mode.

Use a separate test deployment and ports during rollout. In required mode replace the public UDP driver on each configured player port. Never run a parallel raw listener into the same protected galaxy. Keep internal listeners private. Validate all routes advertised through cluster enumeration, including alternate ConnectionServers. A secure LoginServer must exclude incompatible destinations. A secure ConnectionServer independently enforces admission. A port change alone provides no security.

The operator provisions a trusted profile with the server identity, HTTPS account origin and approved DNS names, ports and roles. Bind cluster IDs to approved endpoints. Preserve the DNS name for certificate validation even if legacy routing resolves an IP. Store required mode outside theme assets. No unauthenticated discovery, protocol guessing or automatic fallback on timeout, invalid certificate, unsupported version or unavailable provider. An old client cannot display a modern error on a rejected UDP handshake. Publish the minimum version in the server profile.

## Verified integration points

Win64 `feature/vs2026-win64` and server `feature/account-time-phase1` both link external/3rd/library/udplibrary/UdpLibrary.cpp. The client project is udplibrary.vcxproj and the Linux dependency is the udplibrary target in sharedNetwork/src/CMakeLists.txt. Client paths below are relative to its src directory. The earlier ChatAPI experiment used a different UDP implementation.

| Source | Role |
| --- | --- |
| clientGame/GameNetwork.cpp 338â€“352 | Both game connections set useTcp=false. Select secure mode only for these client connections. |
| sharedNetwork/Connection.cpp 198â€“235 and Service.cpp 70â€“144 | Outbound and listening paths construct UdpManagerMT parameters. Propagate an explicit transport selector in NetworkSetupData. Default to the existing driver. |
| sharedNetwork/UdpLibraryMT/UdpManagerMT.cpp 21 | Forwards parameters to UdpManager. Retain the injected driver's owner until the manager and callbacks are finished. |
| udplibrary/UdpLibrary.hpp and UdpLibrary.cpp | The game uses direct socket I/O by default. SWG_DATAGRAM_DRIVER adds a caller-owned driver to UdpManager::Params. It handles binding, local endpoint queries, sends, receives and port-alive packets. The injected path skips raw ICMP and disables address remapping. |
| LoginServer/LoginServer.cpp and ConnectionServer/ConnectionServer.cpp | Select only the public client services. Leave CentralServer, database and management connections alone. |
| CuiLoginManager.cpp 319 and CuiLoginManagerClusterPing | Cluster ping uses a separate UdpSock. Disable raw probes for secure profiles initially. Use authenticated latency measurements when connected. |
| SwgCuiLoginScreen.cpp 103, 155â€“165 and LoginConnection.cpp 64â€“75 | Reuse the progress screen. Avoid sessionId, credential logging, password textboxes and the username suppression heuristic. |
| LoginServer/ClientConnection.cpp 157â€“263 and AccountTimeApi.cpp 154 | Existing path derives Station ID from the name and can skip resolution under external auth. Dispatch secure admission before this path. |
| LoginServer.cpp 1283â€“1288, GameNetwork.cpp 615, ConnectionServerConnection.cpp 67, ConnectionServer/ClientConnection.cpp 272 | Existing LoginClientToken â†’ ClientIdMsg handoff. Require separate authorization on the second connection and cross-check the identity before accepting the token. |

### Current native integration status

Use -DSWG_DATAGRAM_DRIVER=ON for an isolated Linux CMake build. From its exe/linux directory, run bash ../../src/tests/regression/RequiredTransportStartup.sh in a network-disabled container without drivers. Both processes must refuse startup with status 1. The optional C++ entry points are compiled with SWG_DATAGRAM_DRIVER. Define it consistently across a clean build of every dependent target because it changes the layout of UdpManager::Params and NetworkSetupData. Default builds have no dependency on MsQuic. The define alone leaves normal login unchanged.

- Win64 GameNetwork::connectAuthenticatedLoginServer takes an already admitted driver, clears saved in-memory credential fields and preserves the version handshake with empty identity fields. Once selected, the client blocks ordinary login retries and raw cluster pings and requires a fresh admitted world driver from its provider. Legacy mode retains existing authentication.
- LoginServer::installLoginDriver accepts a listener driver before singleton construction. Only the public player service receives it. The MT wrapper takes a verified identity under the UDP lock. The driver must perform prior authorization outside that lock. Once selected, missing admission or client-supplied credentials cause disconnect. Admin names remain blocked. Before issuing the inner token, LoginServer asynchronously checks the verified name and Station ID against the account service. Pending lookups are cancelled on disconnect.
- ConnectionServer::installPlayerDrivers requires a private driver and a separate public driver when that listener is enabled. The authenticated world connection must supply a fresh, one-use identity matching both fields of the secure game token before /admit reserves any gameplay capacity.
- The local profile now wires both native services and Win64 to MsQuic. Keep required mode off on live servers pending deployment and lifecycle tests.

### Transport implementation boundary

1. Start the outer QUIC connection first. Validate certificate chain, hostname, role-specific versioned ALPN and DATAGRAM support. Disable early data (0-RTT), active migration and legacy port remapping in v1. Require a fresh admission after disconnect. No gameplay dispatch before admission.
2. Pair a stable per-connection handle and generation with the inner UDP peer. Use the authenticated connection context for authorization. IP and port are routing information only. Prevent stale packets and callbacks from being attributed to a new connection when addresses are reused. Expose the observed endpoint for audit and rate limits.
3. Bridge async callbacks to the existing polling driver with bounded per-peer and global queues. Copy received bytes before returning from callbacks. Retain send buffers until the library releases them. Do not call game code from transport callbacks. Preserve SocketReceive's no-data convention (-1), honor buffer limits and avoid blocking the game thread. Route port-alive traffic through the same connection. Tear down pending authorizations, queues and callbacks before freeing driver state.
4. Both ConfigSharedNetwork.cpp trees default maxRawPacketSize to 496 bytes. Check actual configured sizes and negotiated MaxSendLength in both directions before starting SWG. Recheck changes at runtime. Reject an insufficient path with a clear diagnostic. Never truncate, assume a fixed overhead or rely on IP fragmentation. Measure actual maximum frames including protocol overhead.
5. Enforce handshake budgets, idle timeouts, queue byte limits and rate limits before allocating expensive game state. Redact credentials, callback URLs and packet payloads from logs, crash reports and diagnostic capture. Protect API backchannels with HTTPS and scoped service authentication. Do not ship the GAME_KEY to players.

## Authentication and handoff

Use an account-service browser bridge so Keycloak remains replaceable. The C# service handles provider-specific OIDC configuration and issuer/subject validation. Keep Keycloak as the default. Cognito still needs interoperability testing. Usernames may match SWG names, but the verified ownership mapping determines the permanent Station ID. Never claim an imported account by matching a name.

1. **Direct launch.** Win64 starts an OS-browser authorization flow before initiating SWG login. Use a native public client with authorization code, S256 PKCE, fresh state and an ephemeral loopback IP listener bound before opening the browser. Validate the exact callback path and state, expire the transaction and close the listener on success or cancellation. The service handles upstream OIDC redirects, nonce and token validation. Use a maintained authorization server library for the native grant. The current Razor portal cookie is not a native grant. Keep provider tokens and client secrets server-side.
2. **Launcher.** The .NET 10 LTS Avalonia launcher can sign in through the same browser first. For v1 start Win64 with a trusted profile identifier only. Let the client obtain its own authorization through the existing browser SSO session. A brief browser redirect may still be visible. Test provider SSO and any forced reauthentication settings. If seamless launch requires IPC later, use a restricted inherited handle and a one-use exchange bound to the child instance. Never pass credentials on the command line, in station.cfg, environment variables or theme files.
3. **Game grant.** Issue a narrowly scoped account API session to the native client. Use sender-constrained access with a per-run key via a supported DPoP implementation. Check token audience, proof key, method, URL, access-token hash, freshness and replay identifiers. Keep keys and credentials in memory. No provider password or provider bearer token enters either game protocol.
4. **LoginServer admission.** After the authenticated QUIC handshake, the server registers a fresh random challenge with the account API over its authenticated backchannel. Bind it to this live connection, service instance, role and deployment. Send the challenge on that connection's control stream. Win64 requests a 256-bit opaque ticket over HTTPS for that challenge. The API checks ownership, account policy and destination. Return the ticket only on that same QUIC connection. LoginServer redeems it with the locally recorded challenge over HTTPS. Atomically consume once within 30 seconds and return the authoritative Station ID, canonical login and session reference. Bind admission to this connection only. Reject mismatched challenges, wrong audiences, expired tickets and duplicate redemption. Store only ticket digests. Do not expose an approval endpoint accepting arbitrary challenges via browser links.
5. **Character list.** Once admitted, allow the inner connection. Preserve the version check and existing enumeration sequence. In secure mode LoginClientId carries no password. Resolve the identity from the admitted peer and reject conflicting client identity. Never route through legacy credential validation, name-derived login or the manual game code. Preserve existing account restrictions and staff checks. Issue the existing inner login token within the encrypted connection.
6. **Galaxy admission.** Establish a separate QUIC connection to an approved ConnectionServer. Repeat the challenge and ticket exchange for the selected galaxy, target instance and authenticated login session. Require agreement between the verified grant and the inner token's Station ID and canonical name. Validate character ownership, discipline and the concurrent session lease before world entry. Multiple characters and galaxy switches require separate admissions. Never consume a gameplay slot merely for viewing the character list.
7. **Lifecycle.** On cancellation discard pending transactions. On lost redemption responses issue a new challenge and ticket. Never retry a spent ticket. Expire abandoned challenges. Reconnect using a fresh grant after checking policy again. Renew or release leases through the server. Keep browser sign-out, account switch and game disconnect distinct. The old 16-character manual game code remains confined to its existing development path.

A signed bearer credential alone does not prevent reuse by a holder. The intended protections are authenticated encryption on both connections, proof of possession at the API, and atomic redemption bound to a specific connection. This protects traffic in transit. It does not hide peer addresses, timing or packet sizes, or protect a compromised endpoint.

## First login to a galaxy

When an authenticated player enters a galaxy for the first time, automatically provision missing galaxy records with their permanent Station ID. This occurs at server admission before enumeration, never in the desktop sign-in probe. The existing LoginServer requests an avatar list by Station ID. An empty roster is valid and must lead to character creation. It is insufficient evidence that an account is missing.

* If the identity already owns an account, reuse its ID across galaxies. Check the authoritative local mapping where the server persists one. Create only required missing records, with uniqueness enforced in the database. Concurrent retries must converge on the same mapping. Never create a placeholder character or a transfer account_map entry.
* For a genuinely new identity, check registration policy, identity limits, reserved names, legacy records and conflicts before allocating a permanent ID through the account service. Use a verified identity and approved canonical login. Preserve existing imported IDs and require operator-verified linking for unclaimed legacy names.
* A timeout, unavailable database, ownership mismatch or conflicting login/ID is not a missing record. Stop admission, log the reason and preserve existing records. Retry partial provisioning with the same ID. Preserve account creation time, veteran credit and existing characters.

Test a new identity, an existing account entering a second galaxy, an empty roster, simultaneous first logins, import conflicts and database outages.

## Launcher and patcher boundary

Use **.NET 10 LTS and Avalonia**. Ship a default Star Wars-inspired theme with original or licensed assets. Provide an owner-supplied, versioned theme package for logos, backgrounds, colors, typography and layout presets. Keep security prompts, server identity, authentication origins and update trust roots in the trusted shell. No executable plugins, scripts or arbitrary XAML from theme downloads.

Plan a signed, versioned update manifest per operator and channel with separately scoped game files and theme assets. Use established update tooling with rollback and expiry protection. Validate hashes, lengths, paths and file types before atomic activation. Keep the last working package and a built-in theme fallback. Reject traversal, symlink escapes and unsigned changes. Decide the owner configuration UI, file catalog and patch distribution when implementing the patcher.

## Prototype and release gates

The [isolated Windows x64 â†” Linux x64 harness](../tests/transport/README.md) now exercises both UDP libraries with temporary certificates. The optional identity test also joins browser sign-in to the encrypted probe for a single synthetic account. This has no live game integration.

| Test | Required result |
| --- | --- |
| Build without MsQuic, old config, Win32 and Win64 | Same legacy connection behavior and existing external auth. Required mode fails startup without support. |
| Secure handshake, wrong certificate/hostname/role, disabled DATAGRAM, unreachable endpoint | Only a verified matching endpoint succeeds. No raw retry or credential prompt in game. |
| Driver round-trip, port-alive, configured maximum, reduced MTU, reordered and lost packets | Preserve datagram boundaries. No truncation or plaintext escape. Confirm reliable delivery and bounded queues. |
| Direct start, launcher start, cancelled browser, expired transaction | Both entry points share policy. Cancellation leaves no authorized connection. |
| Concurrent ticket redemption, wrong peer, stale reconnect, wrong galaxy, missing account service | At most one successful redemption for the intended connection. Others denied before protected state. |
| Character list, create, delete, select, zone, reconnect, ground and space combat | Existing gameplay works. Validate duplicate-character protection and global online limits. |
| Controlled capture using synthetic markers on both player ports | Verify protected transport throughout, no raw probes or credentials. Check logs separately. Capture alone cannot establish security. |
| Baseline versus prototype at idle and under load | Record handshake time, p50/p95/p99 latency, loss, retransmission, bytes, CPU, memory and queue depth. Agree performance budgets before rollout. |

Remaining validation includes MsQuic packaging on supported hosts, callback lifetime under shutdown, path MTU and congestion behavior. Keep DTLS as the alternative if measurements rule out QUIC. No automatic downgrade between them.

## Isolated native login

Use the pinned MsQuic 2.6.5 artifacts from tests/transport/Test-Transport.ps1. Configure both Linux applications with -DSWG_DATAGRAM_DRIVER=ON, -DSWG_MSQUIC_INCLUDE pointing to the directory containing msquic.h and -DSWG_MSQUIC_LIBRARY pointing to the matching shared object. Install the runtime in the container. Use the client repository's tools/build-vs2026/QUIC.md in a separate build tree.

Keep the database disposable and publish only 127.0.0.1 UDP ports 44453 (login) and 44463 (world). The client expects the advertised endpoint 127.0.0.1:44463 and galaxy swg. Use the existing enabled [AccountService] configuration with authenticationMode=required, an HTTPS endpoint for accounts-api and the usual private apiKey. Set quicAuthority, quicCertificate and quicPrivateKey to paths to game/ca.crt, game/server.crt and game/server.key inside the game container. Set quicLoginKey and quicWorldKey to separate random 32-byte hex credentials shared with the corresponding API settings. Keep secrets outside source control.

The browser helper uses the local development identity service. Each listener uses a separate challenge and single-use grant. This test supports one configured linked account, eight peer slots per listener and 1200-byte game datagrams. Restart the client for a fresh session. Test cancellation, saturation, reconnects, shutdown and remote trust provisioning before release.

### Certificate maintenance

Run tests/transport/Renew-LocalCertificates.sh with bash as root in a dedicated Linux development container with OpenSSL, flock and persistent private /credentials. Start with an empty directory. Only this job may access authority/. Mount game/ read-only in the game container and api/ read-only in Kestrel (UID 1654). Deliver only the public ca.crt to the client as quic-ca.crt through a trusted channel.

Run at startup or schedule a daily check inside that administrative environment, for example

    15 3 * * * /bin/bash /opt/swg/Renew-LocalCertificates.sh

Monitor errors and renewal messages. The job replaces 90-day leaves within 30 days of expiry. Drain and restart affected services to load replacements. Plan CA rollover and distribute new trust before expiry. Keep these local hostnames and keys out of production.

### Operator SSH

Gameplay requires no SSH credentials. For a separate operator key rotation, use a fresh filename and a passphrase with `ssh-keygen -t ed25519 -a 64 -f ~/.ssh/swg-operator-next`. Have the administrator add only the .pub key with existing restrictions. Keep the old session available and verify a second session using `ssh -o StrictHostKeyChecking=yes -o IdentitiesOnly=yes -o IdentityAgent=none -i ~/.ssh/swg-operator-next user@host`. Retire the old authorization only after verification. Do not give the game or certificate job access to operator keys.

## References

- [QUIC DATAGRAM, RFC 9221](https://www.rfc-editor.org/rfc/rfc9221.html) and [TLS for QUIC, RFC 9001](https://www.rfc-editor.org/rfc/rfc9001.html)
- [MsQuic connection events](https://github.com/microsoft/msquic/blob/main/docs/api/QUIC_CONNECTION_EVENT.md) and [datagram send API](https://github.com/microsoft/msquic/blob/main/docs/api/DatagramSend.md)
- [DTLS 1.3, RFC 9147](https://www.rfc-editor.org/rfc/rfc9147.html)
- [Native application OAuth, RFC 8252](https://www.rfc-editor.org/rfc/rfc8252.html) and [DPoP, RFC 9449](https://www.rfc-editor.org/rfc/rfc9449.html)
- [The Update Framework metadata](https://theupdateframework.io/metadata/)
