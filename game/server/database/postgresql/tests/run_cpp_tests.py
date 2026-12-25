#!/usr/bin/env python3
"""Compile and run standalone C++ tests for src_postgresql.

Always runs PostgresStatement/PgValue unit tests on -m64 (and -m32 when
multilib headers/libs are available). When PGDATABASE is set and libpq is
available, also compiles and runs test_pg_libpq against that database.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[4]
SRC_PG = REPO_ROOT / "engine" / "shared" / "library" / "sharedDatabaseInterface" / "src_postgresql"


def compile_and_run(cmd, binary, label, inventory=None):
    res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
    if res.returncode != 0:
        print("COMPILE FAIL [{}]:\n{}{}".format(label, res.stdout, res.stderr), file=sys.stderr)
        return False
    command = [str(binary)] + (["--contracts"] if inventory is not None else [])
    run = subprocess.run(command, input=inventory, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
    if run.stdout:
        print("[{}] {}".format(label, run.stdout.strip()), flush=True)
    if run.returncode != 0:
        print("RUN FAIL [{}]:\n{}".format(label, run.stderr), file=sys.stderr)
        return False
    return True


def can_compile_m32(gxx, workdir):
    probe = workdir / "m32_probe.cpp"
    probe.write_text("#include <string>\nint main(){return int(sizeof(void*)==4 ? 0 : 1);}\n")
    out = workdir / "m32_probe"
    res = subprocess.run([gxx, "-m32", "-std=c++17", str(probe), "-o", str(out)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return res.returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("auto", "64", "32", "both"), default="auto")
    parser.add_argument("--skip-libpq", action="store_true")
    parser.add_argument("--contracts", action="store_true", help="describe the server queries on a full scratch schema")
    args = parser.parse_args()
    if args.contracts and (args.skip_libpq or not os.environ.get("PGDATABASE")):
        parser.error("--contracts requires libpq and PGDATABASE")

    gxx = shutil.which("g++")
    if not gxx:
        print("g++ not found; skipping C++ tests", file=sys.stderr)
        return 0

    ok = True
    with tempfile.TemporaryDirectory(prefix="swg-pg-cpp-") as tmp:
        workdir = Path(tmp)
        arches = []
        if args.arch == "64":
            arches = ["-m64"]
        elif args.arch == "32":
            arches = ["-m32"]
        elif args.arch == "both":
            arches = ["-m64", "-m32"]
        else:
            arches = ["-m64"]
            if can_compile_m32(gxx, workdir):
                arches.append("-m32")
            else:
                print("32-bit multilib not available; running -m64 only", flush=True)

        for arch in arches:
            out = workdir / f"test_pg_statement_{arch[2:]}"
            cmd = [
                gxx, arch, "-std=c++17", "-Wall", "-Wextra",
                f"-I{SRC_PG}",
                str(HERE / "test_pg_statement.cpp"),
                str(SRC_PG / "PostgresStatement.cpp"),
                "-o", str(out),
            ]
            if not compile_and_run(cmd, out, f"test_pg_statement {arch}"):
                ok = False

        if not args.skip_libpq and os.environ.get("PGDATABASE"):
            out = workdir / "test_pg_libpq"
            extra_includes = []
            pg_config = shutil.which("pg_config")
            if pg_config:
                inc = subprocess.run([pg_config, "--includedir"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
                if inc.returncode == 0 and inc.stdout.strip():
                    extra_includes.append("-I{}".format(inc.stdout.strip()))
            if not extra_includes:
                for folder in ("/usr/include/postgresql", "/usr/include/pgsql", "/opt/swg/include/pgsql"):
                    if (Path(folder) / "libpq-fe.h").is_file():
                        extra_includes.append("-I" + folder)
                        if folder.startswith("/opt/swg/"):
                            extra_includes.append("-L/opt/swg/lib")
                        break
            cmd = [
                gxx, "-m64", "-std=c++17", "-Wall", "-Wextra",
                f"-I{SRC_PG}",
                *extra_includes,
                str(HERE / "test_pg_libpq.cpp"),
                str(SRC_PG / "PostgresStatement.cpp"),
                "-lpq",
                "-o", str(out),
            ]
            inventory = None
            if args.contracts:
                import query_contracts
                inventory = query_contracts.contracts()
            if not compile_and_run(cmd, out, "test_pg_libpq -m64", inventory):
                ok = False
        elif not args.skip_libpq:
            print("[test_pg_libpq] SKIPPED (PGDATABASE not set)", flush=True)

    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
