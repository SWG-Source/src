-- This baseline is separate from Oracle's historical update scripts.
-- Serialize first startup and fail closed on a foreign or newer database.
select pg_advisory_xact_lock(110299, 272);
do $$
begin
    if current_setting('server_version_num')::integer < 140000 then
        raise exception 'SWG requires PostgreSQL 14 or later';
    end if;
    if current_setting('server_encoding') <> 'UTF8' then
        raise exception 'SWG requires a UTF8 database';
    end if;
    if current_schema() <> 'public' or current_schema() is null then
        raise exception 'Use a dedicated database with the public schema first in the search path';
    end if;
    if to_regclass('public.version_number') is null and (
        exists (select 1 from pg_class where relnamespace = 'public'::regnamespace)
        or exists (select 1 from pg_proc where pronamespace = 'public'::regnamespace)
    ) then
        raise exception 'Refusing to initialize a nonempty database without an SWG schema version';
    end if;
end $$;
