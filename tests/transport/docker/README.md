# Remote QUIC development galaxy

This two-host Compose profile extends an existing PostgreSQL SWG world image. It uses an existing disposable database on an isolated Docker network, a workstation running the development account API, and a dedicated Win64 client directory. It does not provision a fresh galaxy or replace the production installer. Test data and private credentials must stay outside the repository. Copy this directory to a private working directory on each host.

## Host setup

1. Build the Linux targets as described in [secure Win64 transport](../../../docs/secure-win64-transport.md). Put the resulting LoginServer and ConnectionServer in runtime/ with real files named libmsquic.so.2 and libnuma.so.1 from the same Linux build environment. Use a base image with /swg-main as its working directory, /entrypoint.sh and /config-templates. The context allowlist excludes private configuration.
2. On the galaxy host create private/ with mode 0700. Run `bash issue.sh world`. Keep the private keys on this host. Supply game-ca.crt to the client through a trusted channel as quic-remote-ca.crt and client-ca.crt to the workstation as tls/client-ca.crt.
3. On the workstation create tls/ and put the account API's public CA there as api-ca.crt. Run the gateway issuer as root in a disposable Linux container with the private working directory mounted at /work, for example
   `docker run --rm --network none -v "$PWD:/work" -w /work gcc:14 bash issue.sh gateway`.
   The nginx process (UID 101) must be able to traverse tls/. Copy only gateway-ca.crt to the galaxy host as private/ca.crt. Keep the CA private keys outside all service mounts.
4. Set ACCOUNT_IP to the workstation's LAN IPv4 address and ACCOUNT_NETWORK to the existing Docker network providing accounts-api:8443. Run `docker compose -f gateway.yaml up -d` on the workstation. The gateway requires a client certificate on TCP 18443 and forwards only the test listener and game API paths over verified HTTPS. Keep the browser and administrator endpoints local.
5. On the galaxy host use the isolated [AccountService] configuration in private/quic.cfg, with endpoint=https://accounts-gateway:18443, quicAuthority=/certs/ca.crt, quicCertificate=/certs/server.crt and quicPrivateKey=/certs/server.key. Keep its three API credentials separate. Set permissions to 0600. Compose sets SWG_ACCOUNT_CLIENT_PEM to the combined TLS client certificate and key. The game role env file should contain only PGPASSWORD for the disposable swg database role.

Set the following in the galaxy host's private .env file.

| Variable | Value |
|---|---|
| WORLD_IMAGE | Existing compatible PostgreSQL game image |
| GAME_ENV | Path to the isolated game role env file |
| TEST_NETWORK | Docker network for the isolated database |
| TEST_DB | Isolated PostgreSQL 19 container DNS name |
| TEST_IP | Galaxy host LAN IPv4 address |
| ACCOUNT_IP | Workstation LAN IPv4 address |

Run `docker compose config -q` and `docker compose build`. Stop the previous isolated world before starting this one with `docker compose up -d --no-build`. Keep the database running. Only one world may own the test database at a time. Check `docker compose ps` for both UDP sockets and wait for the cluster ready message in logs. The health check measures bound ports only. The test image uses ephemeral chat state.

## Win64 and maintenance

Use the secure Win64 build with the updated SwgQuicNative.dll. Set SWG_QUIC_IPV4 to TEST_IP in the client process. The client uses UDP 45453 and 45463 and validates swg-test.invalid using the dedicated remote CA. Inner game routes remain loopback. Unset the variable for the workstation-only test. No SSH port forwards are needed. Restrict the published ports to the test LAN.

Run each issuer daily in its original private directory. The seven-day leaves regenerate within one day of expiry. Schedule a controlled restart of each affected service to pick up changes. Replace and redistribute the development authorities before their 180-day expiry. This profile has no automatic restart or production certificate management.

For rollback stop the test world with `docker compose stop world`, restart the previous isolated world and stop the workstation gateway with `docker compose -f gateway.yaml stop`. Leave the external database running if it uses temporary storage.
