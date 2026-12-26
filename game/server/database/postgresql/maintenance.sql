create or replace function gold_override_load_objvar_overrides(text)
returns table (object_id bigint, name_id integer, type integer, value varchar) language sql stable as $$
    -- The locator list is per connection even when a second schema owns the base data.
    select * from loader_load_object_variables()
$$;

create or replace function lazy_deleter_purge_objects_bulk(ids bigint[], n integer, log_level integer)
returns void language plpgsql as $$
declare
    relation text;
begin
    perform swg_check_batch(n, cardinality(ids));
    foreach relation in array array[
        'armor', 'battlefield_marker_objects', 'biographies', 'building_objects', 'cell_objects',
        'city_objects', 'creature_objects', 'experience_points', 'factory_objects', 'guild_objects',
        'harvester_installation_objects', 'installation_objects', 'intangible_objects', 'location_lists',
        'manf_schematic_attributes', 'manf_schematic_objects', 'manufacture_inst_objects', 'mission_objects',
        'object_variables', 'planet_objects', 'player_objects', 'player_quest_objects', 'property_lists',
        'resource_container_objects', 'scripts', 'ship_objects', 'static_objects', 'swg_characters',
        'tangible_objects', 'temp_characters', 'token_objects', 'universe_objects', 'vehicle_objects',
        'waypoints', 'weapon_objects'
    ] loop
        execute format('delete from %I where object_id = any($1)', relation) using ids;
    end loop;
    delete from battlefield_participants where region_object_id = any(ids) or character_object_id = any(ids);
    delete from messages where target = any(ids);
    delete from objects where object_id = any(ids);
end $$;

create or replace function data_cleanup_run_cleanup()
returns void language sql as $$
    delete from messages m where not exists (select 1 from objects o where o.object_id = m.target)
$$;

create or replace function data_cleanup_run_fix_bad_cells()
returns void language plpgsql as $$
declare
    house bigint;
begin
    update objects o set load_with = o.contained_by
    from cell_objects c, objects b where c.object_id = o.object_id and b.object_id = o.contained_by
        and b.contained_by = 0 and o.contained_by <> o.load_with;
    for house in select distinct o.contained_by from objects o join cell_objects c using (object_id)
        join objects b on b.object_id = o.contained_by where o.deleted > 0 and b.deleted = 0
    loop
        update objects set deleted = 13, deleted_date = current_timestamp + interval '100 days'
        where object_id = house or (contained_by = house and deleted > 0
            and object_id in (select object_id from cell_objects));
        perform admin_restore_house(house);
    end loop;
end $$;

create or replace function data_cleanup_getobjectswithexpmessages()
returns setof bigint language sql stable as $$
    select target from messages where method = 'C++experience'
    group by target having count(*) > 100 order by count(*) desc
$$;

create or replace function data_cleanup_getexperiencegrants(bigint)
returns setof varchar language sql stable as $$
    select data from messages where target = $1 and method = 'C++experience'
$$;

create or replace function data_cleanup_delete_experience(bigint)
returns void language sql as $$ delete from messages where target = $1 and method = 'C++experience' $$;

create or replace function data_cleanup_grant_experience(bigint, varchar)
returns void language sql as $$
    insert into messages(message_id, target, method, data, call_time, guaranteed, delivery_type)
    values (objectidmanager_get_single_id(), $1, 'C++experience', $2, 0, 'Y', 0)
$$;

create or replace function data_cleanup_object_variable_name_cleanup()
returns integer language sql as $$
    with removed as (
        delete from object_variable_names where id in (
            select n.id from object_variable_names n where not exists (
                select 1 from object_variables v where v.name_id = n.id) limit 9999)
        returning 1
    ) select count(*)::integer from removed
$$;

create or replace function data_cleanup_orphaned_object_cleanup()
returns integer language sql as $$
    with changed as (
        update objects set deleted = 7 where object_id in (
            select o.object_id from objects o where o.deleted = 0 and o.contained_by <> 0
            and not exists (select 1 from objects p where p.object_id = o.contained_by) limit 24999)
        returning 1
    ) select count(*)::integer from changed
$$;

create or replace function data_cleanup_market_attributes_cleanup()
returns integer language sql as $$
    with removed as (
        delete from market_auction_attributes where (item_id, attribute_name) in (
            select a.item_id, a.attribute_name from market_auction_attributes a
            where not exists (select 1 from market_auctions m where m.item_id = a.item_id) limit 9999)
        returning 1
    ) select count(*)::integer from removed
$$;

create or replace function data_cleanup_messages_cleanup()
returns integer language sql as $$
    with removed as (
        delete from messages where message_id in (
            select m.message_id from messages m where not exists (
                select 1 from objects o where o.object_id = m.target) limit 49999)
        returning 1
    ) select count(*)::integer from removed
$$;

create or replace function data_cleanup_vendor_object_cleanup()
returns integer language sql as $$
    with changed as (
        update objects set deleted = 9 where object_id in (
            select o.object_id from objects o join objects v on o.contained_by = v.object_id
            where o.deleted = 0 and v.script_list like '%terminal.vendor:%'
            and not exists (select 1 from market_auctions m where m.item_id = o.object_id) limit 24999)
        returning 1
    ) select count(*)::integer from changed
$$;

create or replace function data_cleanup_broken_object_cleanup()
returns integer language plpgsql as $$
declare
    relation text;
    total integer := 0;
    n integer;
begin
    foreach relation in array array[
        'building_objects', 'cell_objects', 'city_objects', 'creature_objects', 'factory_objects',
        'harvester_installation_objects', 'installation_objects', 'intangible_objects', 'manf_schematic_objects',
        'manufacture_inst_objects', 'mission_objects', 'planet_objects', 'player_objects', 'ship_objects',
        'static_objects', 'tangible_objects', 'token_objects', 'universe_objects', 'vehicle_objects', 'weapon_objects'
    ] loop
        execute format('delete from %1$I where object_id in (
            select t.object_id from %1$I t where not exists (
                select 1 from objects o where o.object_id = t.object_id) limit 9999)', relation);
        get diagnostics n = row_count;
        total := total + n;
    end loop;
    return total;
end $$;

create or replace function datalookup_get_structures_for_purge(integer)
returns table (object_id bigint, owner_id bigint) language sql stable as $$
    select o.object_id, t.owner_id from objects o join tangible_objects t using (object_id)
    join players p on p.character_object = t.owner_id
    where p.station_id = $1 and o.contained_by = 0 and o.deleted = 0
      and o.type_id in (1112885583, 1212763727, 1296649807)
      -- Exclude city halls and faction headquarters.
      and o.object_template_id not in (
         2104917241, -1402078881, -1650739949, 1078805016, -1085193189, -2036447549,
         -1503538066, 1083153409, -1889839602, 2103485856, -1318727266, -447776542,
         -278088733, 456016075, 2103180392, -1782254683, 1221154416, 943757712,
         344955127, -1651881206, -1428516812, 121334480, -1391658348, 585958560,
         1568866170, -970221632, 1490696786, -274776875, 1419804026, -1907246,
         -714325274, -2102543938, -382786695)
$$;

create or replace function datalookup_get_vendors_for_purge(integer)
returns table (object_id bigint, owner_id bigint, object_name varchar) language sql stable as $$
    with recursive contents(id) as (
        select object_id from datalookup_get_structures_for_purge($1)
        union
        select o.object_id from objects o join contents c on o.contained_by = c.id
    )
    select o.object_id, t.owner_id, o.object_name from objects o join tangible_objects t using (object_id)
    where o.deleted = 0 and o.script_list like '%terminal.vendor:%' and (
        t.owner_id in (select character_object from players where station_id = $1)
        or o.object_id in (select id from contents))
$$;

create or replace function purge_process_update_account_list(source_table regclass)
returns void language plpgsql as $$
declare
    invalid boolean;
begin
    -- The external feed can use unsigned IDs. Resolve the supplied table
    -- through regclass and bind the normalized station IDs as signed int32.
    execute format('select exists(select 1 from %s where user_id is null or user_id <> trunc(user_id)
                    or user_id < -2147483648 or user_id > 4294967295)', source_table) into invalid;
    if invalid then raise exception 'Invalid station ID in %', source_table; end if;
    execute format('insert into statuses(id, description, do_purge, reviewed)
        select distinct status, status_desc, ''N'', ''N'' from %s on conflict (id) do nothing', source_table);
    execute format('with feed as (
        select (case when user_id >= 2147483648 then user_id - 4294967296 else user_id end)::integer as id,
               bool_or(s.do_purge = ''Y'') as purge, max(f.close_date) as closed
        from %s f join statuses s on s.id = f.status group by f.user_id
    )
    insert into purge_accounts as p (station_id, purge_phase, purge_start_date)
    select id, case when purge then 1 else 0 end,
           case when purge then coalesce(closed, current_timestamp) end from feed
    on conflict (station_id) do update set purge_phase = excluded.purge_phase,
                                           purge_start_date = excluded.purge_start_date
    where (p.purge_phase = 0) <> (excluded.purge_phase = 0)', source_table);
end $$;

create or replace function purge_process_get_account_for_purge(integer, integer)
returns integer language sql as $$
    update purge_accounts set purge_lock = current_timestamp where station_id = (
        select station_id from purge_accounts where purge_phase = $1 and
            coalesce(purge_phase_date, purge_start_date) < current_timestamp - $2 * interval '1 day'
            and (purge_lock is null or purge_lock < current_timestamp - interval '1 day')
        order by purge_start_date limit 1 for update skip locked)
    returning station_id
$$;

create or replace function purge_process_set_purge_status(integer, integer)
returns void language sql as $$
    update purge_accounts set purge_phase = $2, purge_lock = null,
        purge_phase_date = case when $2 <> 0 then current_timestamp end,
        purge_start_date = case when $2 <> 0 then purge_start_date end where station_id = $1
$$;

create or replace function station_players_update_character(
    varchar, bigint, varchar, varchar, double precision, double precision, double precision,
    varchar, integer, integer, varchar, integer, bigint, bigint, bigint, integer)
returns void language sql as $$
    insert into character_profile as t (cluster_name, character_id, character_name, object_name, x, y, z,
        scene_id, cash_balance, bank_balance, object_template_name, station_id, contained_by,
        create_time, played_time, num_lots)
    values ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13,
        timestamp '1969-12-31 17:00' + $14 * interval '1 second',
        timestamp '1969-12-31 17:00' + $15 * interval '1 second', $16)
    on conflict (cluster_name, character_id) do update set
        character_name = coalesce($3, t.character_name), object_name = coalesce($4, t.object_name),
        x = coalesce($5, t.x), y = coalesce($6, t.y), z = coalesce($7, t.z),
        scene_id = coalesce($8, t.scene_id), cash_balance = coalesce($9, t.cash_balance),
        bank_balance = coalesce($10, t.bank_balance), object_template_name = coalesce($11, t.object_template_name),
        station_id = coalesce($12, t.station_id), contained_by = coalesce($13, t.contained_by),
        create_time = coalesce(excluded.create_time, t.create_time),
        played_time = coalesce(excluded.played_time, t.played_time), num_lots = coalesce($16, t.num_lots)
$$;
