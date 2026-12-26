# Server regression CI

Both workflows run on pushes to `master`, pull requests targeting `master`,
and manual dispatch. The [portable suite](../../.github/workflows/server-regressions.yml)
tests both 32-bit and 64-bit code. The [legacy build](../../.github/workflows/compile-src.yml)
compiles the full 32-bit server.

Pull requests test the submitted **head SHA** in isolation. Pushes and manual
runs test the event's commit. Artifacts record `git rev-parse HEAD`, logs and
compiler or container identity. Shell pipelines use Bash `pipefail`, so `tee`
cannot hide a compiler or test failure. Tokens have read-only repository permission.

## Portable matrix

Ubuntu 22.04 with `g++-multilib` builds fresh executables on both ABIs:

| Runner | 32-bit | 64-bit |
| --- | ---: | ---: |
| `tools/test-wire-compatibility/run.py` | 19 passes | 20 passes |
| `tools/test-wire-compatibility/run-timestamps.py` | 16 passes | 22 passes |
| `tools/ci/run-parsing.py` | 41 oracle lines | 41 oracle lines |
| `tools/ci/run-debughelp.py` | 7 passes | 7 passes |
| `tools/ci/run-clocks.py` | 7 clocks pass | 7 clocks pass |

Run the same commands locally with `python3 RUNNER --bits 32` (or `64`).
No cached libraries, Oracle installation, VM or live cluster are needed.
The existing wire runners enforce exact pass totals. Their README documents
stand-ins, compile-only writers, skipped cases and known coverage limits.

The parsing runner compiles the existing `integer_parsing_test.cpp` and four
production translation units: CommandParser, DynamicVariable, UnicodeUtils and
utf8. Unused functions are removed by linker section garbage collection; there
are no parser stand-ins. Its complete combined output must match the checked-in
41-line oracle, and a nonzero process status is always a failure. This is the
same oracle used by the full-library shell runner, not a newly recorded result.
It exercises parser contracts, not every parsing caller or service integration.

## Legacy build

The existing legacy image (amd64 despite the `i386` repository name) receives that exact checkout as a read-only source
mount. The job sets `-Dbuild=/home/swg/swg-main/build` so the compiler can write
outside that mount. A standalone local build defaults to `src/build/` to keep
its CMake cache separate from the parent installer. The CI job cleans its
build directory first. Checkout and artifact actions run on the modern host. The image is pinned by digest and its digest/architecture are recorded on every
run. Ant explicitly requests a 32-bit target build. The image already contains
Oracle headers in `/usr/include/oracle/18.3/client`, outside its `ORACLE_HOME`;
the job adds that existing path to `CMAKE_INCLUDE_PATH`. No SDK is downloaded.

A successful legacy build does not establish a full 64-bit server build or live
cluster compatibility. The portable suites omit the optional mission fixtures
that require full same-revision server libraries, full-message and persistence
coverage, oversized containers at real call sites, nested rollback, and
byte-buffer overflow. Native full-cluster acceptance remains a separate gate.

The clock runner builds `clock_robustness_test.cpp` against each real clock
implementation: ServerClock (with `time()` replaced in the test process, so
it can step the host clock back and forward), both UdpLibrary copies and all
four TcpLibrary copies. It checks that game time never goes backwards, that
the network clocks are monotonic and keep their sync-stamp bits, and that the
TcpLibrary clock actually reads a clock.

Calendar boundaries, the string-search narrowing scan and SQL audit generation
also run in the portable matrix. The audit test never connects to a database.
Clock, OsFile and Miff use the freshly built server libraries/tool in
the legacy build via `run-built-regressions.sh`; those checks currently run only
on the legacy 32-bit build. Their 64-bit automation remains open, not a passing
or skipped portable-matrix result. Full-library tests are not replaced with
stand-ins to avoid their real build prerequisites. OsFile requires sparse-file
support; DebugHelp also builds an opposite-class ELF with multilib and compares
its symbol lookup to `addr2line`.

The standalone DebugHelp runner builds the original test against production
DebugHelp.cpp and Mutex.cpp without stand-ins. It requires all six test checks
and an independent `addr2line` comparison, including an opposite-class ELF
that must be built rather than skipped. Both the executable and known shared
object use `-gdwarf-4`, matching the legacy compiler's debug format; this does
not claim support for modern DWARF5 or PIE binaries. Temporary binaries are
compiled afresh and removed after the run. The legacy full-library job also
retains its existing DebugHelp test.
