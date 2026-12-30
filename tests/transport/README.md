# Phase 2A • Win64 to Linux transport probe

This is a standalone experiment for the [secure transport design](../../docs/secure-win64-transport.md). It compiles external/3rd/library/udplibrary/UdpLibrary.cpp in both checkouts with SWG_DATAGRAM_DRIVER. Both branches must contain the matching driver interface. No production build files, accounts, game services or server settings are involved.

## Reproduce

Use 64-bit Windows, PowerShell 7.5+, Visual Studio 2026 C++ tools, Docker Desktop with Linux containers, and a checkout of client-tools on feature/vs2026-win64. From the server checkout run:

```powershell
./tests/transport/Test-Transport.ps1 -Win64Root E:/swg-win64
```

Override -VcVars with the path to vcvars64.bat if needed. The runner downloads checksum-pinned MsQuic 2.6.5 OpenSSL binaries, platform headers and Debian libnuma. The gcc:14 image needs Debian 13 amd64. It builds in a fresh temporary directory printed at exit. The VS 18 compiler encountered an optimizer failure during the initial standalone build, so the probe uses /Od. Do not infer release-client performance from these numbers.

Each case publishes one random UDP port on host loopback. Private keys live in the disposable Linux container's tmpfs. Only public certificates leave the container. No system certificate installation or verification bypass is required. The runner removes its server containers and retains the temporary build directory for inspection.

## What was tested

1. A plain UDP control passes a null udpDriver to UdpManager so it uses the library's stock platform driver. A separate invocation injects the QUIC driver on both sides. There is no fallback between them.
2. The encrypted case waits for a verified handshake, matching application protocol and sufficient negotiated DATAGRAM capacity before constructing the inner manager. A synthetic two-byte marker checks the port-alive send path. Wrong inner destination, oversized send and empty receive are checked explicitly.
3. The unmodified inner managers negotiate a connection and echo twelve synthetic messages byte for byte. Five small reliable exchanges use normal buffering, four force a flush at both ends, then come a 496-byte payload, a fragmented 4096-byte payload and one unbuffered unreliable exchange. The QUIC client deliberately discards the next full 496-byte inner frame during the 4096-byte send. Successful reassembly demonstrates recovery by the inner reliable channel. This is a single injected loss, not a general loss simulation.
4. Separate runs with an unrelated trust certificate, a mismatched certificate hostname and a wrong ALPN must fail before starting the inner manager. Expected transport statuses are specific to this Windows MsQuic package.

## Concurrent connections and replacement

The additional swg-multi-v1 case runs three independent Win64 UdpManager instances in one process. They share one Linux listener and one server UdpManager. This case uses the same QUIC transport with an isolated test ALPN. The three-slot bound is a test fixture, independent of character and account limits.

- Each accepted connection has a stable callback context, a receive queue capped at 128 frames and at most 128 outstanding sends. The manager thread polls ready peers round-robin. Callbacks never dispatch game messages.
- Payloads have distinct labels and byte patterns. Each client verifies its own replies over four rounds alternating 32-byte messages and fragmented 4096-byte messages. A fourth connection must fail when full. The server also asserts that it recorded exactly one capacity refusal.
- After round two, the first client shuts down its QUIC connection. The server waits for shutdown completion, closes the handle, discards queued frames, checks outstanding sends and disconnects the old inner connection. The two surviving clients must receive the retirement notification before a replacement connects.
- The replacement gets a new synthetic address. The server attempts a send to the retired address while all slots are occupied again and requires rejection. The run must finish with 12 correct echoes, zero receive overflows and four retired routes.

The probe assigns monotonically increasing synthetic ports 44456 through 65535 on a virtual loopback address. It refuses new connections on exhaustion. This prevents address reuse during this short test but limits the listener lifetime. A real server needs generation-aware routing across the entire transport and game lifecycle, including failed admission, half-open connections, timeouts and address reuse. Never use the synthetic address for player identity, IP policy or audit.

## Local observations

The earlier probe used ChatAPI sources, which are separate from the game library. The corrected run on 2026-12-29 used the game-linked sources and passed all six cases. Representative 32-byte round trips including game-library polling and OS scheduling:

| Mode | Buffered median (5) | Explicit flush median (4) |
| --- | ---: | ---: |
| Stock UDP | 124.3 ms | 31.0 ms |
| QUIC DATAGRAM | 124.3 ms | 31.0 ms |

The tunnel sent full 496-byte frames both ways. The common buffering delay is worth accounting for when measuring login. These small samples do not quantify transport overhead. The loop calls GiveTime and sleeps for 1 ms, which may take longer on Windows. No production timing settings changed.

## Optional authenticated handoff

Use -BuildOnly to produce both executables without running the six standalone cases. In the adjacent swg-accounts checkout, run tests/Identity.ps1 -TransportBuild with the printed temporary directory. See the account README for test requirements. Two disposable listeners use separate certificates, API credentials and UDP ports for login and galaxy entry. Each accepts only swg-admission-v1, with a single connection and one reliable, server-initiated stream. Galaxy entry requires a completed login for the same account and desktop session. The control exchange uses a 64-character challenge, a 64-character one-use ticket and a one-byte success response. The server obtains its challenge and verified identity over a separate loopback connection to the test API.

Both drivers reject early sends and discard incoming game datagrams until admitted. The test requires an exact match for its synthetic account, rejects another challenge and a replay, then exercises UdpConnection::TakeLogin. It rejects a supplied credential, accepts the verified fixture once, rejects a second claim and completes the same 12-message exchange. Both client/listener pairs execute under the identity harness. The harness also checks rejection of requests for the wrong listener role. Do not use this fixture protocol with real accounts. It does not carry a production LoginClientToken or implement character selection.

## Before game integration

The six standalone cases exercise UdpManager directly, without UdpManagerMT, game compression callbacks, a real character or an authenticated player. The standalone cases authenticate only the server certificate. No packet capture or load test was performed. The adapter must stay out of production until the following work is complete.

- Bind a fresh account-service admission to each verified QUIC connection independently for login and galaxy entry. Reject all SWG messages before admission.
- Replace the fixed test slots and finite synthetic address space with production routing. Exercise concurrent shutdown, queue pressure and repeated reconnects under load.
- Exercise the game wrappers, path MTU changes, delayed and reordered traffic, sustained loss, reconnects and the Win32 compatibility matrix. Verify traffic on both test ports with synthetic markers. Measure optimized builds under load.
