# Star Wars Galaxies Source Code (C++) Repository

This is the main server code for SWGSource 1.2 as originally forked from the https://bitbucket.org/stellabellumswg/ repository.  Please see that repository for original publication and alteration credit.

## Building the Linux server

New installations on the prepared VM use PostgreSQL 19 and a 64-bit server.
From `swg-main` run `ant swg`, then `ant start`. The parent selects the matching
source. See the [PostgreSQL build and migration guide](game/server/database/postgresql/README.md).

Keep existing installations on their configured database and architecture when
updating. Standalone CMake builds still default to Oracle. Both 32-bit and
64-bit Oracle builds remain available. Thanks to Apathy for helping bring
64-bit support to SWG Source.

The [swg-main Docker setup](https://github.com/SWG-Source/swg-main/tree/master/docker)
builds a **64-bit** server by default. For a native Oracle build, run the commands
below from the [swg-main](https://github.com/SWG-Source/swg-main) root with its
submodules initialized and the matching JDK and Oracle Instant Client installed.

| Target | Setting in `swg-main/local.properties` | Build command |
| --- | --- | --- |
| 32-bit (Ant default for legacy VMs) | `bits = 32` | `ant compile_src` |
| 64-bit | `bits = 64` | `ant compile_src` |

If your installation paths differ from the [defaults](https://github.com/SWG-Source/swg-main/blob/master/build.properties),
override the corresponding Java and Oracle paths in `local.properties`.
Use a separate checkout and build directory when testing a different
architecture or database. Keep the working installation for rollback. Check the resulting executable with
`file build/bin/SwgGameServer`.

The build type is independent of the architecture. `src_build_type` defaults
to `RELEASE`. See [server regression CI](tools/ci/README.md) for test coverage
and the [64-bit server review](docs/server64-review.md) for database upgrade
and compatibility checks.

## Profiling and Using Profiles (IN-WORK)

To generate LLVM profiles, set `compiler = clang` and
`src_build_type = RELWITHDEBINFO` in `swg-main/local.properties` and rebuild.

Add export LLVM_PROFILE_FILE="output-%p.profraw" to your startServer.sh file. 

WHILE THE SERVER IS RUNNING do a ps -a to get the pid's of each SWG executable. And take note of which ones are which.

After you cleanly exit (shutdown) the server, and ctrl+c the LoginServer, move each output-pid.profraw to a folder named for it's process.

Then, proceed to combine them into usable profiles for the compiler:

llvm-profdata merge -output=code.profdata output-*.profraw

Finally, then replace the profdata files with the updated versions, within the src/ tree.

See http://clang.llvm.org/docs/UsersManual.html#profiling-with-instrumentation for more information.

# More Information

See https://swg-source.github.io/ for more information on the SWG Source project.

Join the SWGSource Discord if you would like to contribute:  https://discord.gg/j53cMj9
