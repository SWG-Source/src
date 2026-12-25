do $$
begin
    if (select count(*) from public.version_number) <> 1 or not exists (
        select 1 from public.version_number where version_number = 272 and min_version_number <= 272
    ) then
        raise exception 'Expected the SWG version 272 PostgreSQL schema';
    end if;
    if to_regclass('public.swg_text_format') is not null then
        if (select version = 1 and ascii(encoded_nul) = 983040 from public.swg_text_format) is not true then
            raise exception 'Unknown SWG PostgreSQL text format. Check the server revision';
        end if;
    end if;
    if not exists (select 1 from public.station_id_scheme where id = 1 and scheme in ('gcc32', 'gcc64')) then
        raise exception 'Unknown station ID scheme. Resolve the original scheme before starting LoginServer';
    end if;
    if (select count(*) from public.clock where last_save_time is not null) <> 1 then
        raise exception 'Missing or ambiguous world clock';
    end if;
    if (select count(*) from public.free_object_ids where end_id is null) <> 1 then
        raise exception 'Missing or ambiguous open object ID range';
    end if;
    if exists (
        select 1 from (
            select start_id, end_id, lead(start_id) over (order by start_id) as next_start
            from public.free_object_ids
        ) r where start_id < 1 or end_id < start_id or end_id >= next_start
               or (end_id is null and next_start is not null)
               or end_id - start_id >= 2147483647
    ) then
        raise exception 'Invalid or overlapping object ID ranges';
    end if;
end $$;
