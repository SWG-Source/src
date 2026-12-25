#!/usr/bin/env python3
"""End-to-end PostgreSQL tests for export_pg.sql and stationIdScheme --postgresql.

Requires:
  - PGDATABASE pointing at a disposable empty PostgreSQL database (plus standard
    PGHOST/PGPORT/PGUSER/libpq auth env vars).
  - STATION_ID_SCHEME_BIN pointing at the compiled stationIdScheme executable.
"""
import os
from pathlib import Path
import subprocess
import unittest

HERE = Path(__file__).resolve().parent.parent
PG_ROOT = HERE.parents[1] / "postgresql"
EXPORT_PG = HERE / "export_pg.sql"


def gcc32_hash(name):
    data = name.encode("utf-8")
    m = 0x5BD1E995
    h = (0xC70F6907 ^ len(data)) & 0xFFFFFFFF
    i = 0
    rem = len(data)
    while rem >= 4:
        k = int.from_bytes(data[i : i + 4], "little")
        k = (k * m) & 0xFFFFFFFF
        k ^= k >> 24
        k = (k * m) & 0xFFFFFFFF
        h = (h * m) & 0xFFFFFFFF
        h ^= k
        i += 4
        rem -= 4
    if rem == 3:
        h ^= data[i + 2] << 16
    if rem >= 2:
        h ^= data[i + 1] << 8
    if rem >= 1:
        h ^= data[i]
        h = (h * m) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * m) & 0xFFFFFFFF
    h ^= h >> 15
    return h & 0xFFFFFFFF


def gcc64_hash(name):
    data = name.encode("utf-8")
    mask = 0xFFFFFFFFFFFFFFFF
    mul = ((0xC6A4A793 << 32) + 0x5BD1E995) & mask
    length = len(data)
    len_aligned = length & ~0x7
    h = (0xC70F6907 ^ ((length * mul) & mask)) & mask
    for i in range(0, len_aligned, 8):
        k = int.from_bytes(data[i : i + 8], "little")
        k = (k * mul) & mask
        k ^= k >> 47
        k = (k * mul) & mask
        h ^= k
        h = (h * mul) & mask
    tail = length & 0x7
    if tail:
        d = 0
        for n in range(tail - 1, -1, -1):
            d = ((d << 8) + data[len_aligned + n]) & mask
        h ^= d
        h = (h * mul) & mask
    h = (((h ^ (h >> 47)) * mul) & mask)
    h = (h ^ (h >> 47)) & mask
    return h & 0xFFFFFFFF


def signed32(u):
    u &= 0xFFFFFFFF
    return u - 0x100000000 if u >= 0x80000000 else u


def psql(sql_text=None, sql_file=None, quiet=False):
    cmd = ["psql", "-X", "-w", "-v", "ON_ERROR_STOP=1"]
    if quiet:
        cmd.append("-qAt")
    if sql_file is not None:
        # Apply each schema fixture atomically, including on slower VM disks.
        cmd.extend(["-1", "-f", str(sql_file)])
        return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
    return subprocess.run(cmd, input=sql_text, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)


def run_tool(args, stdin_text):
    binary = os.environ["STATION_ID_SCHEME_BIN"]
    return subprocess.run([binary, *args], input=stdin_text, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)


def reset_schema():
    res = psql("DROP SCHEMA public CASCADE; CREATE SCHEMA public;")
    if res.returncode != 0:
        raise RuntimeError(res.stdout + res.stderr)
    for f in ("schema.sql", "views.sql"):
        res = psql(sql_file=PG_ROOT / f)
        if res.returncode != 0:
            raise RuntimeError(f"{f}: {res.stdout}{res.stderr}")


def export_ids():
    res = psql(sql_file=EXPORT_PG, quiet=True)
    if res.returncode != 0:
        raise RuntimeError(res.stdout + res.stderr)
    return res.stdout


def seed_gcc64_world(label=True):
    # Pick two non-numeric accounts (one >= 2^31 under gcc64 to test signed/unsigned folding)
    # and one numeric account that stays unchanged.
    acc1 = "alice"
    acc2 = "akilleez"  # gcc64 = 2404701341 (signed -1890265955)
    acc_num = "12345"

    a1_64, a1_32 = gcc64_hash(acc1), gcc32_hash(acc1)
    a2_64, a2_32 = gcc64_hash(acc2), gcc32_hash(acc2)
    assert a1_64 != a1_32 and a2_64 != a2_32
    assert a2_64 >= 0x80000000, f"expected high-bit gcc64 id for {acc2}, got {a2_64}"

    s1_64, s1_32 = signed32(a1_64), signed32(a1_32)
    s2_64, s2_32 = signed32(a2_64), signed32(a2_32)

    lines = [
        "BEGIN;",
        f"INSERT INTO account_info (station_id) VALUES ({s1_64}), ({s2_64}), (12345);",
        f"INSERT INTO accounts (station_id) VALUES ({s1_64}), ({s2_64}), (12345);",
        f"INSERT INTO account_reward_events (station_id, event_id) VALUES ({s1_64}, 1), ({s2_64}, 1);",
        f"INSERT INTO account_reward_items (station_id, item_id) VALUES ({s1_64}, 10), ({s2_64}, 20);",
        f"INSERT INTO extra_character_slots (station_id, cluster_id, character_type_id, num_extra_slots) VALUES ({s1_64}, 1, 1, 1);",
        f"INSERT INTO feature_id_transactions (station_id, cluster_id, character_id, item_id, count) VALUES ({s1_64}, 1, 1001, 50, 1);",
        f"INSERT INTO purge_accounts (station_id, purge_phase) VALUES ({s2_64}, 1);",
        f"INSERT INTO swg_characters (station_id, cluster_id, character_name, object_id) VALUES ({s1_64}, 1, 'AliceChar', 1001), ({s2_64}, 1, 'AkilChar', 1002), (12345, 1, 'NumChar', 1003);",
        # account_extract holds one id in unsigned form (a2_64), one in signed form (s1_64), and one numeric (12345)
        f"INSERT INTO account_extract (user_id, subscription_id) VALUES ({s1_64}, 1), ({a2_64}, 2), (12345, 3);",
        f"INSERT INTO players (character_object, station_id) VALUES (1001, {s1_64}), (1002, {s2_64}), (1003, 12345);",
        f"INSERT INTO player_objects (object_id, station_id) VALUES (2001, {s1_64}), (2002, {s2_64}), (2003, 12345);",
        f"INSERT INTO temp_characters (object_id, station_id) VALUES (3001, {s1_64});",
        f"INSERT INTO account_map (parent_id, child_id) VALUES ({s1_64}, {s2_64});",
        f"INSERT INTO character_profile (cluster_name, character_id, station_id) VALUES ('swg', 1001, {s1_64});",
        # Character objects with system.accountUsername witnesses (mix uppercase/whitespace for alice)
        "INSERT INTO object_variable_names (id, name) VALUES "
        "(1, 'system.accountUsername'), "
        "(2, 'player_structure.admin_all_characters'), "
        "(3, 'chronicles.quest_creator_station_id'), "
        "(4, 'manf.owner_station_id'), "
        "(5, 'other.int_var');",
        f"INSERT INTO objects (object_id, objvar_0_name, objvar_0_type, objvar_0_value) VALUES "
        f"(1001, 'system.accountUsername', 4, '  ALICE  '), "
        f"(1002, 'system.accountUsername', 4, '{acc2}'), "
        f"(1003, 'system.accountUsername', 4, '{acc_num}'), "
        f"(4001, 'manf.owner_station_id', 0, '{s2_64}');",
        f"INSERT INTO object_variables (object_id, name_id, type, value, detached) VALUES "
        f"(4002, 2, 0, '{s1_64}', 0), "
        f"(4002, 3, 0, '{s2_64}', 0), "
        f"(4002, 4, 0, '{s1_64}', 0), "
        f"(4002, 5, 0, '{s1_64}', 0), "   # decoy: unrelated int objvar must stay
        f"(4003, 2, 4, '{s1_64}', 0), "   # decoy: string type (4) must stay
        f"(4004, 2, 0, '{s1_64}', 1);",   # decoy: detached=1 must stay
        # Cell permissions: list 3 (allow) & list 4 (ban) A: entries move; list 5 & c: stay; numeric stays
        f"INSERT INTO property_lists (object_id, list_id, value) VALUES "
        f"(5001, 3, 'A:{s1_64}'), "
        f"(5001, 4, 'A:{s2_64}'), "
        f"(5001, 3, 'A:12345'), "
        f"(5001, 5, 'A:{s1_64}'), "
        f"(5001, 3, 'c:{s1_64}');",
    ]
    if label:
        lines.append("INSERT INTO station_id_scheme (id, scheme, basis) VALUES (1, 'gcc64', 'evidence');")
    lines.append("COMMIT;")
    res = psql("\n".join(lines))
    if res.returncode != 0:
        raise RuntimeError(res.stdout + res.stderr)
    return {
        "s1_64": s1_64,
        "s1_32": s1_32,
        "s2_64": s2_64,
        "s2_32": s2_32,
        "a2_64": a2_64,
    }


@unittest.skipUnless(
    os.environ.get("PGDATABASE") and os.environ.get("STATION_ID_SCHEME_BIN"),
    "set PGDATABASE and STATION_ID_SCHEME_BIN",
)
class StationIdSchemePostgresTest(unittest.TestCase):
    def setUp(self):
        reset_schema()

    def test_classify_empty_and_assert(self):
        ids_tsv = export_ids()
        self.assertEqual(ids_tsv.strip(), "")
        res = run_tool(["--postgresql", "classify"], ids_tsv)
        self.assertEqual(res.returncode, 0, res.stderr)
        apply = psql(res.stdout)
        self.assertEqual(apply.returncode, 0, apply.stderr)
        row = psql("SELECT scheme || '|' || basis FROM station_id_scheme;", quiet=True).stdout.strip()
        self.assertEqual(row, "gcc32|new")

        # Already labelled: classify must refuse.
        res2 = run_tool(["--postgresql", "classify"], export_ids())
        self.assertNotEqual(res2.returncode, 0)

    def test_verify_never_replaces_a_label_and_rejects_conflicts(self):
        seed_gcc64_world(label=True)
        ids = export_ids()
        verified = run_tool(["--postgresql", "verify"], ids)
        self.assertEqual(verified.returncode, 0, verified.stderr)
        self.assertEqual(verified.stdout, "")
        for invalid in (ids.replace("label\tgcc64", "label\tgcc32"),
                        ids + "label\tgcc64\tevidence\n",
                        "\n".join(line for line in ids.splitlines() if not line.startswith("label"))):
            self.assertNotEqual(ids, invalid)
            result = run_tool(["--postgresql", "verify"], invalid)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, "")
        row = psql("SELECT scheme FROM station_id_scheme;", quiet=True)
        self.assertEqual(row.stdout.strip(), "gcc64")

    def test_assert_rejects_contradiction(self):
        seed_gcc64_world(label=False)
        res = run_tool(["--postgresql", "assert", "gcc32"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        res_ok = run_tool(["--postgresql", "assert", "gcc64"], export_ids())
        self.assertEqual(res_ok.returncode, 0, res_ok.stderr)
        apply = psql(res_ok.stdout)
        self.assertEqual(apply.returncode, 0, apply.stderr)
        row = psql("SELECT scheme || '|' || basis FROM station_id_scheme;", quiet=True).stdout.strip()
        self.assertEqual(row, "gcc64|asserted")

    def test_rekey_check_and_apply_full_world(self):
        w = seed_gcc64_world(label=True)
        tsv = export_ids()

        # --check runs and rolls back everything
        chk = run_tool(["--postgresql", "rekey", "--check"], tsv)
        self.assertEqual(chk.returncode, 0, chk.stderr)
        chk_apply = psql(chk.stdout)
        self.assertEqual(chk_apply.returncode, 0, chk_apply.stdout + chk_apply.stderr)
        self.assertIn("check passed in this schema", chk_apply.stdout + chk_apply.stderr)
        self.assertEqual(
            psql("SELECT scheme FROM station_id_scheme;", quiet=True).stdout.strip(),
            "gcc64",
        )
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )

        # Real rekey commits all tables, objvars, permissions, account_extract, and label
        rk = run_tool(["--postgresql", "rekey"], tsv)
        self.assertEqual(rk.returncode, 0, rk.stderr)
        rk_apply = psql(rk.stdout)
        self.assertEqual(rk_apply.returncode, 0, rk_apply.stdout + rk_apply.stderr)

        def scalar(q):
            res = psql(q, quiet=True)
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            return res.stdout.strip()

        self.assertEqual(scalar("SELECT scheme || '|' || basis FROM station_id_scheme;"), "gcc32|evidence")
        self.assertEqual(scalar("SELECT station_id FROM players WHERE character_object = 1001;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT station_id FROM players WHERE character_object = 1002;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM players WHERE character_object = 1003;"), "12345")
        self.assertEqual(scalar("SELECT station_id FROM player_objects WHERE object_id = 2002;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM accounts WHERE station_id = %d;" % w["s1_32"]), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT station_id FROM account_info WHERE station_id = %d;" % w["s2_32"]), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM account_reward_events WHERE station_id = %d;" % w["s1_32"]), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT station_id FROM account_reward_items WHERE item_id = '20';"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM extra_character_slots WHERE cluster_id = 1;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT station_id FROM feature_id_transactions WHERE character_id = 1001;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT station_id FROM purge_accounts;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM swg_characters WHERE object_id = 1002;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT station_id FROM temp_characters WHERE object_id = 3001;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT parent_id || '|' || child_id FROM account_map;"), f"{w['s1_32']}|{w['s2_32']}")
        self.assertEqual(scalar("SELECT station_id FROM character_profile WHERE character_id = 1001;"), str(w["s1_32"]))

        # account_extract folded unsigned a2_64 -> s2_32, s1_64 -> s1_32, 12345 stayed
        extract_ids = sorted(int(x) for x in scalar("SELECT user_id FROM account_extract ORDER BY user_id;").splitlines())
        self.assertEqual(extract_ids, sorted([w["s1_32"], w["s2_32"], 12345]))

        # Packed + unpacked objvars moved; decoys stayed
        self.assertEqual(scalar("SELECT objvar_0_value FROM objects WHERE object_id = 4001;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4002 AND name_id = 2;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4002 AND name_id = 3;"), str(w["s2_32"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4002 AND name_id = 4;"), str(w["s1_32"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4002 AND name_id = 5;"), str(w["s1_64"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4003 AND name_id = 2;"), str(w["s1_64"]))
        self.assertEqual(scalar("SELECT value FROM object_variables WHERE object_id = 4004 AND name_id = 2;"), str(w["s1_64"]))

        # Property lists: lists 3/4 A: moved; list 5, c:, and numeric stayed
        perms = set(scalar("SELECT list_id || '|' || value FROM property_lists;").splitlines())
        self.assertEqual(
            perms,
            {
                f"3|A:{w['s1_32']}",
                f"4|A:{w['s2_32']}",
                "3|A:12345",
                f"5|A:{w['s1_64']}",
                f"3|c:{w['s1_64']}",
            },
        )

        # Re-applying the same script fails; re-exporting is refused because label is now gcc32
        self.assertNotEqual(psql(rk.stdout).returncode, 0)
        self.assertNotEqual(run_tool(["--postgresql", "rekey"], export_ids()).returncode, 0)

    def test_rekey_refuses_midflight_new_id_and_rolls_back(self):
        w = seed_gcc64_world(label=True)
        tsv = export_ids()
        rk = run_tool(["--postgresql", "rekey"], tsv)
        self.assertEqual(rk.returncode, 0, rk.stderr)
        # Insert an unexpected id after export
        psql("INSERT INTO accounts (station_id) VALUES (987654);")
        res = psql(rk.stdout)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("987654", res.stdout + res.stderr)
        # Nothing changed
        self.assertEqual(psql("SELECT scheme FROM station_id_scheme;", quiet=True).stdout.strip(), "gcc64")
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )

    def test_rekey_refuses_unwitnessed_extra_tab_and_bad_account_extract(self):
        seed_gcc64_world(label=True)
        # Unwitnessed id
        psql("INSERT INTO accounts (station_id) VALUES (555111);")
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("555111", res.stderr)

        # Extra tab in export line
        bad_tsv = "100\tbad\tname\tplayers.station_id\n"
        self.assertNotEqual(run_tool(["--postgresql", "rekey"], bad_tsv).returncode, 0)

        # Out-of-range account_extract value (neither signed nor unsigned 32-bit)
        reset_schema()
        seed_gcc64_world(label=True)
        psql("INSERT INTO account_extract (user_id, subscription_id) VALUES (5399930627, 99);")
        self.assertNotEqual(run_tool(["--postgresql", "rekey"], export_ids()).returncode, 0)

        # Duplicate folded account_extract rows (signed and unsigned form of same id)
        reset_schema()
        w = seed_gcc64_world(label=True)
        psql(f"INSERT INTO account_extract (user_id, subscription_id) VALUES ({w['s2_64']}, 99);")
        tsv = f"{w['s1_64']}\talice\tplayers.station_id\n{w['s2_64']}\takilleez\tplayers.station_id\n12345\t12345\tplayers.station_id\nlabel\tgcc64\tevidence\n"
        rk = run_tool(["--postgresql", "rekey"], tsv)
        self.assertEqual(rk.returncode, 0, rk.stderr)
        res = psql(rk.stdout)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("both their signed and unsigned forms", res.stdout + res.stderr)

    # --- Expanded parity tests covering all 17 additional cases ---

    def _base_tsv_lines(self, w, label=None):
        lines = [
            f"{w['s1_64']}\talice\tplayers.station_id",
            f"{w['s2_64']}\takilleez\tplayers.station_id",
            "12345\t12345\tplayers.station_id",
        ]
        if label is not None:
            lines.append(f"label\t{label}\tevidence")
        return lines

    def test_unlabelled_db_rekey_inserts_gcc32_label(self):
        w = seed_gcc64_world(label=False)
        rk = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertEqual(rk.returncode, 0, rk.stderr)
        res = psql(rk.stdout)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual(
            psql("SELECT scheme || '|' || basis FROM station_id_scheme;", quiet=True).stdout.strip(),
            "gcc32|evidence",
        )
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_32"]),
        )

    def test_already_labelled_gcc32_refused_and_rerun_fails(self):
        seed_gcc64_world(label=False)
        psql("INSERT INTO station_id_scheme (id, scheme, basis) VALUES (1, 'gcc32', 'evidence');")
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("gcc32", res.stderr)

        # Synthetic gcc64 export script must also fail against a gcc32-labelled DB.
        reset_schema()
        w = seed_gcc64_world(label=False)
        psql("INSERT INTO station_id_scheme (id, scheme, basis) VALUES (1, 'gcc32', 'evidence');")
        rk = run_tool(["--postgresql", "rekey"], "\n".join(self._base_tsv_lines(w, label="gcc64")) + "\n")
        self.assertEqual(rk.returncode, 0, rk.stderr)
        apply = psql(rk.stdout)
        self.assertNotEqual(apply.returncode, 0)
        self.assertIn("other than gcc64", apply.stdout + apply.stderr)

    def test_collision_new_id_equals_existing_db_id_refused(self):
        # Insert an account whose station_id equals alice's gcc32 target id.
        w = seed_gcc64_world(label=True)
        psql(f"INSERT INTO accounts (station_id) VALUES ({w['s1_32']});")
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("collid", res.stderr.lower())

    def test_collision_two_ids_mapping_to_same_new_id_refused(self):
        # Synthetic export where two distinct IDs both witness to the same gcc32 target.
        alice_64 = signed32(gcc64_hash("alice"))
        fake_other = signed32(gcc64_hash("alice") ^ 1)
        tsv = (
            f"{alice_64}\talice\tplayers.station_id\n"
            f"{fake_other}\talice\tplayers.station_id\n"
            "label\tgcc64\tevidence\n"
        )
        res = run_tool(["--postgresql", "rekey"], tsv)
        self.assertNotEqual(res.returncode, 0)

    def test_mixed_db_gcc32_and_gcc64_refused(self):
        w = seed_gcc64_world(label=False)
        carol_32 = signed32(gcc32_hash("carol"))
        psql(
            f"INSERT INTO accounts (station_id) VALUES ({carol_32});\n"
            f"INSERT INTO objects (object_id, objvar_0_name, objvar_0_type, objvar_0_value) "
            f"VALUES (1009, 'system.accountUsername', 4, 'carol');\n"
            f"INSERT INTO players (character_object, station_id) VALUES (1009, {carol_32});"
        )
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("gcc32", res.stderr.lower())

    def test_numeric_only_db_refused_nothing_to_rekey(self):
        psql(
            "INSERT INTO accounts (station_id) VALUES (12345);\n"
            "INSERT INTO objects (object_id, objvar_0_name, objvar_0_type, objvar_0_value) "
            "VALUES (1003, 'system.accountUsername', 4, '12345');\n"
            "INSERT INTO players (character_object, station_id) VALUES (1003, 12345);"
        )
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("nothing to re-key", res.stderr.lower())

    def test_unexplained_witness_refused(self):
        w = seed_gcc64_world(label=True)
        psql(
            "INSERT INTO objects (object_id, objvar_0_name, objvar_0_type, objvar_0_value) "
            "VALUES (1099, 'system.accountUsername', 4, 'definitely_not_alice');\n"
            f"INSERT INTO players (character_object, station_id) VALUES (1099, {w['s1_64']});"
        )
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("definitely_not_alice", res.stderr)

    def test_conflicting_witnesses_on_same_id_refused(self):
        # Synthetic export with two distinct valid gcc64 witnesses mapped to the same ID.
        alice_64 = signed32(gcc64_hash("alice"))
        tsv = (
            f"{alice_64}\talice\tplayers.station_id\n"
            f"{alice_64}\tbob\tplayers.station_id\n"
            "label\tgcc64\tevidence\n"
        )
        res = run_tool(["--postgresql", "rekey"], tsv)
        self.assertNotEqual(res.returncode, 0)

    def test_unsigned_form_in_non_account_extract_column_refused(self):
        w = seed_gcc64_world(label=True)
        # players.station_id is integer, so synthesize the TSV representing an unsigned export value
        tsv = (
            f"{w['s1_64']}\talice\tplayers.station_id\n"
            f"{w['a2_64']}\takilleez\tplayers.station_id\n"
            "12345\t12345\tplayers.station_id\n"
            "label\tgcc64\tevidence\n"
        )
        res = run_tool(["--postgresql", "rekey"], tsv)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("not in the stored form", res.stderr.lower())

    def test_objvar_only_station_id_without_witness_refused(self):
        seed_gcc64_world(label=True)
        psql(
            "INSERT INTO object_variables (object_id, name_id, type, value, detached) "
            "VALUES (4099, 2, 0, '777888', 0);"
        )
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("777888", res.stderr)

    def test_non_stored_objvar_text_refused(self):
        w = seed_gcc64_world(label=True)
        for bad_val in ("0x123", str(w["a2_64"])):
            reset_schema()
            seed_gcc64_world(label=True)
            psql(
                "INSERT INTO object_variables (object_id, name_id, type, value, detached) "
                f"VALUES (4099, 2, 0, '{bad_val}', 0);"
            )
            res = run_tool(["--postgresql", "rekey"], export_ids())
            self.assertNotEqual(res.returncode, 0, f"expected failure for objvar value {bad_val}")

    def test_non_numeric_cell_permission_refused(self):
        seed_gcc64_world(label=True)
        psql("INSERT INTO property_lists (object_id, list_id, value) VALUES (5099, 3, 'A:foo');")
        res = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("foo", res.stderr)

    def test_duplicate_label_lines_refused(self):
        w = seed_gcc64_world(label=True)
        tsv = "\n".join(self._base_tsv_lines(w, label="gcc64") + ["label\tgcc64\tevidence"]) + "\n"
        res = run_tool(["--postgresql", "rekey"], tsv)
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("labels", res.stderr.lower())

    def test_missing_station_id_scheme_table_with_account_info_refuses_and_rolls_back(self):
        w = seed_gcc64_world(label=True)
        rk = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertEqual(rk.returncode, 0, rk.stderr)
        psql("DROP TABLE station_id_scheme;")
        apply = psql(rk.stdout)
        self.assertNotEqual(apply.returncode, 0)
        self.assertIn("no station_id_scheme table", apply.stdout + apply.stderr)
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )

    def test_late_failure_in_property_lists_rolls_back_all_tables(self):
        w = seed_gcc64_world(label=True)
        rk = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertEqual(rk.returncode, 0, rk.stderr)
        # Inject an unexported permission entry after export so rekey fails near the end.
        psql("INSERT INTO property_lists (object_id, list_id, value) VALUES (5099, 3, 'A:999888');")
        apply = psql(rk.stdout)
        self.assertNotEqual(apply.returncode, 0)
        self.assertIn("999888", apply.stdout + apply.stderr)
        # Verify earlier updates were completely rolled back.
        self.assertEqual(
            psql("SELECT station_id FROM account_info WHERE station_id = %d;" % w["s1_64"], quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )
        self.assertEqual(
            psql("SELECT value FROM object_variables WHERE object_id = 4002 AND name_id = 2;", quiet=True).stdout.strip(),
            str(w["s1_64"]),
        )
        self.assertEqual(
            psql("SELECT objvar_0_value FROM objects WHERE object_id = 4001;", quiet=True).stdout.strip(),
            str(w["s2_64"]),
        )
        self.assertEqual(
            psql("SELECT scheme FROM station_id_scheme;", quiet=True).stdout.strip(),
            "gcc64",
        )

    def test_witness_normalization_and_tab_refused(self):
        # seed_gcc64_world already stores '  ALICE  ' as witness; verify tab-in-witness is refused.
        w = seed_gcc64_world(label=True)
        rk = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertEqual(rk.returncode, 0, rk.stderr)
        apply = psql(rk.stdout)
        self.assertEqual(apply.returncode, 0, apply.stdout + apply.stderr)
        self.assertEqual(
            psql("SELECT station_id FROM players WHERE character_object = 1001;", quiet=True).stdout.strip(),
            str(w["s1_32"]),
        )

        # Tab inside witness name produces extra TSV column and must be refused.
        bad_tsv = f"{w['s1_64']}\tal\tice\tplayers.station_id\nlabel\tgcc64\tevidence\n"
        self.assertNotEqual(run_tool(["--postgresql", "rekey"], bad_tsv).returncode, 0)

    def test_multiple_packed_objvar_slots_exported_and_rekeyed(self):
        w = seed_gcc64_world(label=True)
        psql(
            "INSERT INTO objects (object_id, objvar_0_name, objvar_0_type, objvar_0_value, "
            "objvar_19_name, objvar_19_type, objvar_19_value) VALUES "
            f"(4098, 'player_structure.admin_all_characters', 0, '{w['s1_64']}', "
            f"'chronicles.quest_creator_station_id', 0, '{w['s2_64']}');"
        )
        rk = run_tool(["--postgresql", "rekey"], export_ids())
        self.assertEqual(rk.returncode, 0, rk.stderr)
        apply = psql(rk.stdout)
        self.assertEqual(apply.returncode, 0, apply.stdout + apply.stderr)
        self.assertEqual(
            psql("SELECT objvar_0_value || '|' || objvar_19_value FROM objects WHERE object_id = 4098;", quiet=True).stdout.strip(),
            f"{w['s1_32']}|{w['s2_32']}",
        )


if __name__ == "__main__":
    unittest.main()
