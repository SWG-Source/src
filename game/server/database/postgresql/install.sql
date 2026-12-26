\if :fresh
    \ir schema.sql
    \ir seed.sql
\endif
\ir check.sql
-- The importer records the format in the same transaction as the data.
-- Rebuilding a missing helper function must never re-encode stored values.
select not :'fresh'::boolean and to_regclass('public.swg_text_format') is null as legacy_text \gset
-- A source-only checkout change can leave the previous executables in
-- build/bin. A normal start must not convert their data underneath them.
\if :legacy_text
    select :'action' = 'boot' as legacy_boot \gset
    \if :legacy_boot
        do $$ begin raise exception 'Legacy PostgreSQL text format. Back up the stopped world and run ant update_swg before starting'; end $$;
    \endif
\endif
\ir text.sql
\ir core.sql
\ir login.sql
\ir loader.sql
\ir persister.sql
\ir market.sql
\ir admin.sql
\ir maintenance.sql
\ir views.sql
