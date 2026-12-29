# Phase 2A • Win64 to Linux transport probe

This is a standalone experiment for the [secure transport design](../../docs/secure-win64-transport.md). It builds the actual UdpLibrary sources in the two checkouts. No production build files, accounts, game services or server settings are involved.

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

## Local observations

On 2026-12-29 with Win64 320e35f52 and Linux server 88214988, all five cases passed. Representative 32-byte round trips including game-library polling and OS scheduling:

| Mode | Buffered median (5) | Explicit flush median (4) |
| --- | ---: | ---: |
| Stock UDP | 123.2 ms | 31.0 ms |
| QUIC DATAGRAM | 124.2 ms | 31.0 ms |

The tunnel sent full 496-byte frames both ways. The common buffering delay is worth accounting for when measuring login. These small samples do not quantify transport overhead. The loop calls GiveTime and sleeps for 1 ms, which may take longer on Windows. No production timing settings changed.

## Before game integration

The test represents one peer using fixed synthetic inner addresses. It exercises UdpManager directly, without UdpManagerMT, game compression callbacks, a real character or an authenticated player. Only the server certificate is authenticated. No packet capture or load test was performed. The adapter must stay out of production until the following work is complete.

- Bind a fresh account-service admission to each verified QUIC connection independently for login and galaxy entry. Reject all SWG messages before admission.
- Implement a multi-peer listener with generation-safe routing, bounded per-peer resources, disconnect cleanup and shutdown tests under concurrent traffic.
- Exercise the game wrappers, path MTU changes, delayed and reordered traffic, sustained loss, reconnects and the Win32 compatibility matrix. Verify traffic on both test ports with synthetic markers. Measure optimized builds under load.
