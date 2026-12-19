\ir guard.sql
select to_regclass('public.version_number') is null as fresh \gset
\if :fresh
    \ir schema.sql
    \ir seed.sql
\endif
\ir check.sql
\ir core.sql
\ir login.sql
\ir loader.sql
\ir persister.sql
\ir market.sql
\ir admin.sql
\ir maintenance.sql
\ir views.sql
