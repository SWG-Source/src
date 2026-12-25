# Oracle and PostgreSQL driver review

This review covers the combined v272 game and login database on the `postgresql` branch. The tests used disposable worlds, test accounts and synthetic boundary data. Repeat the [release checks](../../../../../../docs/postgresql/INSTALL_READINESS.md) on a restored copy of each representative server before rollout. Keep the live source and all backups intact.

## What changed

| Area | Failure reproduced | Protection |
| --- | --- | --- |
| Auctions and vendors | A timed listing dropped the quantity after the first NUL. Both kinds of listing cut off the description. Older PostgreSQL code also stored separators as tabs. | The game passes complete strings to auction messages. The importer, driver and arrays use the same [packed text format](../README.md#packed-strings-and-existing-postgresql-worlds). The auction readers bind the 15-field result in order. The live reader accepts 4,000 bytes each of name, description and out-of-band data. |
| Text and numeric bindings | C-string copies lost bytes after NUL. Repeated Oracle input binds grew by a byte per call. Some valid names and reward IDs exceeded the read buffers. | Binds use explicit lengths. Narrow data can contain invalid UTF-8 bytes. Unicode binds preserve UTF-16 pairs. Numeric conversions check signed 64-bit IDs, signed storage of unsigned CRCs, finite doubles and single-character flags. |
| Snapshot writes | Multiple changes to one ID in a batch could conflict or lose an earlier sparse update. | Keep set-based writes for distinct keys and apply repeated changes in protocol order. The base object writer processes deletions first. Test all 25 generated families, property lists, variables, messages, resources and market batches. |
| Rollback and offline money | A client-side conversion failure could leave earlier rows committable. A buffered withdrawal could send failure and then success or spend an incomplete balance. | Mark a failed manual PostgreSQL transaction for rollback. Save balances first, apply the bank-first debit in the same transaction, then reply on completion. Negative requests fail. |
| Load and recovery | Nested, cyclic and cross-scene containers could resolve differently. Fractional PostgreSQL sales tax could fail an integer read. | Exercise containment, static parents, ownership and repair. Round market tax on new writes and on reads of older values, retaining existing stored data during an update. |

A previous PostgreSQL installation needs a **saved stop, full backup and matching update before restart**. Keep `public.swg_text_format` in the backup. The earlier branch treated all tabs in an auction name as separators. Only the original source can resolve an ambiguous tab or restore data lost before a save. Existing Oracle servers can remain on Oracle.

The four quest columns hold up to 16,000 bytes in total. A full journal used to classify every two-field completion record as active and cut off the last record on overflow. The shared saver now uses the existing one-field representation for already rewarded completions when space is tight. An exact-fit journal stayed byte-identical. A 16,125-byte test journal compacted to 14,725 bytes and reloaded all 1,000 entries with the original active tasks and reward flags. Both databases stored the four chunks of each test case intact.

## What was checked

- **Server calls.** [The inventory](../tests/query_contracts.py) extracted 232 fixed SQL paths, including generated query modes. The [libpq test](../tests/test_pg_libpq.cpp) translated and described them against the installed schema, checking input count, output count and the order of multi-column readers. This excludes operator SQL in `TaskAnySQL` and the unused `SkillQuery`, `GetAllSkills` and `PreloadListQuery` calls to retired packages.
- **Routine execution.** In a separate PostgreSQL 19 run, function statistics recorded calls to all 134 PL/pgSQL and 98 SQL routines installed in `public`. The test used `track_functions = all` and prevented SQL inlining on the disposable copy only. The ordinary tests ran with normal planner behavior. The 232 routines and 232 C++ paths are different inventories. A single path can use several routines, and a call count says nothing about unvisited branches.
- **Functional coverage.** The tests cover account and cluster limits, character creation and deletion, login and rewards, ID allocation, clocks, biographies, spatial and ownership lookups, inventory, object deltas, scripts, variables, waypoints, resources, messages, quests, structures, commerce, admin operations and cleanup. Eight concurrent sessions reserved 160 distinct ID ranges. One of eight competing debits succeeded against a single funded wallet. See [objects](../tests/objects.py), [operations](../tests/operations.sql), [round trips](../tests/roundtrip.sql), [queries](../tests/queries.sql), [maintenance](../tests/maintenance.sql) and [concurrency](../tests/concurrency.py).
- **Oracle comparison.** The review compared the generated object families column by column and replayed 155 calls across 69 other routines with common inputs. See the differences below. The native binding, snapshot and cluster tests ran on 64-bit PostgreSQL and on both 64-bit and legacy 32-bit Oracle builds. The legacy build needed a 32-bit `libaio.so.1` to run the Oracle client. The PostgreSQL server build is 64-bit.
- **Migration.** A synthetic source populated all 79 tables and included 333 NUL bytes, literal marker characters, malformed bytes and valid Unicode. Verification compared decoded rows on PostgreSQL 14, 16, 18 and 19. Size checks cover all 209 bounded text and flag columns. Additional tests exercised 4,000-byte values, null and empty fields, quotes, backslashes, CR/LF, tabs, supplementary characters, malformed IDs, nonfinite values, character timestamps, 1,024-row batches and short final reads.
- **Failure and recovery.** Client conversion failures, server errors, a disconnected session and a timed-out transaction left no partial snapshot. The next worker transaction succeeded. A template conflict rolled back the packed-text upgrade on 100,000 objects and 10,000 listings. Two successful updates preserved the values. A logical restore from 16 to 19 matched 170,586 rows and five sequence states.

## Live two-planet rehearsal

The Oracle Free 23 world used Corellia and Tatooine, two accounts, 60,543 template mappings, an existing letter and a separate Station Chat backup. The test seeded a terminal, funds and inventory. A protocol client opened the terminal, listed a 42-unit resource for immediate sale and listed a counted item for timed auction. A third fixture exercised a 4,000-byte description and NULs in both an attribute key and value.

1. A saved shutdown and Oracle restart reloaded the listings. `ant migrate_check` verified the copy and left the target empty. `ant migrate_commit` copied 61,942 rows across 79 tables and verified five sequences. An independent comparison of the 627 columns found eight NULs and matched every value after accounting for the configured host address. The integer audit checked 226 columns in 56 tables. The separate SQLite backup matched all nine chat tables.
2. The buyer saw `Minerai étoilé\0 (Wekip)     42`, `Gâteau\0     42`, both descriptions including `\t品\0note` and all 19 attributes of the two player listings. Here `\0` and `\t` denote a single NUL and tab. The buyer paid 1,234 credits each for an immediate purchase and a timed bid, collected the resource and retained the bid after restart. The seller received the pending payment once. Equivalent listings created directly on PostgreSQL matched Oracle after allowing for IDs and timers.
3. In a separate stopped copy, the test shortened two auction timers. The bidder won one listing and the other returned to the seller. A saved restart preserved the pending payout. Both players collected the correct stacks. A PostgreSQL 19 dump and restore reproduced all 62,185 rows, the five sequences and the text-format view.
4. A separate test used a player-owned terminal on a copy of the restore. A character without vendor capacity could not list an item. A qualified trader listed a 42-unit resource, and a saved restart preserved the name, description and all 15 attributes. Another player bought and collected it, then offered it back to the trader. After a second restart the vendor owner saw and bought the offer. The server combined the return with an existing stack of 42. Both balances returned to their starting values and no payout or listing remained. The trader also listed a counted item, cancelled the sale and retrieved all 42 units from the stockroom with no change in funds.
5. In a three-player rehearsal a trader refused a vendor offer after restart. The offer changed from `16385` to `16384` and its creator recovered all 42 units. A separate auction held a bid of 1,234 with a proxy limit of 1,500. An unfunded bid failed. A competing bid of 1,350 was refunded and raised the first bid to 1,351. The competitor then bid 1,700 with a limit of 1,900. The test saved the world, shortened the auction timer and restarted. The original bidder recovered 1,500, the winner recovered the unused 200 and collected 42 units, and the seller received 1,700. The three balances accounted for the listing fee of 16. Neither transaction left a listing, bid, attribute or payment behind.

## Repeat before release

Run the [disposable suite](../README.md#integration-tests) for each supported image. For native tests point `SWG_PG_TEST_BUILD` to a PostgreSQL CMake build and `SWG_PG_TEST_DATABASE` to a new empty database before running `bash tests/run.sh` in this directory. Use the [native test instructions](../../tools/int32_audit/test/README.md) for the equivalent Oracle checks. These tests insert data, create objects and consume IDs. **Never run them on a live world.**

For a deployment rehearsal, use the [offline transfer procedure](../../../../../../docs/postgresql/INSTALL.md#optional-oracle-migration) and a read-only copy of the source. Inspect the packed-field counts from `ant migrate_check`. Rehearsal must leave the destination empty. Use the following read-only checks for the auction name and repeat for the description or other affected fields.

On Oracle, count rows with a separator, the number of NUL bytes and the number of rows containing tabs.

```sql
select count(case when instr(item_name, chr(0)) > 0 then 1 end) as with_nul,
       coalesce(sum(length(item_name) - coalesce(length(replace(item_name, chr(0))), 0)), 0) as nul_bytes,
       count(case when instr(item_name, chr(9)) > 0 then 1 end) as with_tab
from market_auctions;
```

On PostgreSQL, check the format view returns one row with version 1 and compare the counts **before allowing logins or listings to expire**. A literal marker uses four escaped bytes and cannot add a spurious encoded NUL.

```sql
select version, ascii(encoded_nul) from public.swg_text_format;

select count(*) filter (where strpos(item_name, encoded_nul) > 0) as with_nul,
       coalesce(sum(length(item_name) - length(replace(item_name, encoded_nul, ''))), 0) as nul_bytes,
       count(*) filter (where strpos(item_name, chr(9)) > 0) as with_tab
from market_auctions cross join public.swg_text_format;
```

Capture character state and auction rows with a deterministic order at saved stops. Check the original station IDs, item IDs, containment, quantities, fees, escrow, pending messages, owners and both sides of the ledger. Log in twice as the seller to detect duplicate payouts. Repeat the outbid and declined offer tests. Also exercise vendor pack-up and restoration, real player structures and local scripts on the release candidate. See the [live test procedure](live-persistence-and-test-studio.md).

## Boundaries and differences

- A custom journal that still exceeds 16,000 bytes after compaction cannot be represented in v272. The default fallback logs the overflow and retains only complete entries that fit. Strict `fatalOnDataError` mode stops on overflow. Check large journals and investigate these errors before releasing a customized world.
- A header sent to the client still treats a tab as a legacy separator on both backends. The new database layer distinguishes tabs and NULs. The game can limit new auction text to 1,023 UTF-16 units before binding. The larger read buffers protect existing stored data.
- Oracle client settings affect the bytes that reach the source. The live rehearsal used `NLS_LANG=AMERICAN_AMERICA.AL32UTF8` with a matching test database. With the test client default, even `é` could become question marks. Check existing character sets on a clone before changing any client configuration. Invalid narrow bytes round-trip through the driver. Displaying malformed bytes as Unicode can still produce replacement characters.
- Station Chat uses SQLite. In the test, `É` and `星` in a letter lost their high bytes in Station Chat's wide-to-narrow conversion before migration. A verified backup reproduced the stored bytes. Check mail separately because a database move cannot reconstruct the original Unicode. The game database tests preserved non-ASCII biographies and auction text.
- PostgreSQL keeps creature world-space coordinates on insert and fractional account cheat levels. Repeated player additions keep distinct quest fields. The Oracle comparison showed omitted coordinates, integral account levels and duplicated quest fields on those paths. Explicit remove calls delete the six key-only city, factory, guild, manufacture installation, static and universe records whose Oracle remove procedures do nothing. Verify any custom scripts relying on those procedures.
- For an uncertain cutover, keep both worlds stopped and inspect the destination before retrying. A disconnect while waiting for a commit acknowledgement can leave the outcome unknown. Verify durable rows and callbacks before replaying a payment. The tests do not establish crash-proof delivery or cover every possible ordering of game events.
- Rehearse with the site's own data, authentication, account rule, custom tables, packed values, mail, external SQL tools and normal load. Measure memory during large reads because libpq buffers results. Test a complete restore of the database, binaries, configuration and chat as one release.
