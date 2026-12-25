create or replace function persister_add_player(integer, bigint, varchar, varchar)
returns void language sql as $$
    insert into players(station_id, character_object, character_full_name, uc_character_name, create_time)
    values ($1, $2, $3, $4, current_timestamp)
$$;

create or replace function datalookup_check_character_name(varchar)
returns integer language sql stable as $$
    select exists(select 1 from players where uc_character_name = $1)::integer
$$;

create or replace function persister_rename_character(bigint, varchar, varchar)
returns integer language plpgsql as $$
begin
    if exists(select 1 from players where uc_character_name = $3 and character_object <> $1) then
        return 0;
    end if;
    update objects set object_name = $2 where object_id = $1;
    if not found then return 0; end if;
    update players set character_full_name = $2, uc_character_name = $3 where character_object = $1;
    return 1;
end $$;

create or replace function persister_delete_character(p_station integer, p_character bigint, minutes integer)
returns integer language plpgsql as $$
declare
    result integer := 0;
begin
    perform 1 from players where station_id = p_station and character_object = p_character for update;
    if not found then return 1; end if;
    with recursive contents(id) as (
        select object_id from objects where load_with = p_character
        union
        select o.object_id from objects o join contents c on o.load_with = c.id
    )
    update objects set deleted = (select reason_code from delete_reasons where tag = 'CharacterDeleted'),
                       deleted_date = current_timestamp
    where deleted = 0 and object_id in (select id from contents);
    delete from players where station_id = p_station and character_object = p_character
        and current_timestamp - create_time < minutes * interval '1 minute';
    if found then result := 2; end if;

    insert into messages(message_id, target, method, call_time, guaranteed, delivery_type)
    select objectidmanager_get_single_id(), o.object_id, 'msgDestroyStructure', 0, 'Y', 1
    from objects o join tangible_objects t using (object_id)
    where t.owner_id = p_character and o.deleted = 0 and
          (exists (select 1 from building_objects b where b.object_id = o.object_id)
           or exists (select 1 from installation_objects i where i.object_id = o.object_id));
    return result;
end $$;

create or replace function persister_add_object_variable_batch(
    ids bigint[], names integer[], types integer[], vals varchar[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(types), cardinality(vals));
    insert into object_variables(object_id, name_id, type, value, detached)
    select distinct on (id, name) id, name, typ, val, 0
    from unnest(ids, names, types, vals) with ordinality v(id, name, typ, val, seq)
    order by id, name, seq desc
    on conflict (object_id, name_id) do update
    set type = excluded.type, value = excluded.value, detached = 0;
end $$;

create or replace function persister_update_object_variable_batch(
    ids bigint[], names integer[], types integer[], vals varchar[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(types), cardinality(vals));
    update object_variables t set type = v.type, value = v.value, detached = 0
    from (select distinct on (id, name_id) id, name_id, type, value
          from unnest(ids, names, types, vals) with ordinality u(id, name_id, type, value, seq)
          order by id, name_id, seq desc) v
    where t.object_id = v.id and t.name_id = v.name_id;
end $$;

create or replace function persister_remove_object_variable_batch(ids bigint[], names integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names));
    delete from object_variables t using unnest(ids, names) v(id, name_id)
    where t.object_id = v.id and t.name_id = v.name_id;
end $$;

create or replace function persister_clear_scripts(bigint)
returns void language sql as $$ delete from scripts where object_id = $1 $$;

create or replace function persister_save_message_batch(
    ids bigint[], targets bigint[], methods varchar[], vals varchar[], times integer[],
    guarantees char[], deliveries integer[], n integer, log_level integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(targets), cardinality(methods),
        cardinality(vals), cardinality(times), cardinality(guarantees), cardinality(deliveries));
    insert into messages(message_id, target, method, data, call_time, guaranteed, delivery_type)
    select * from unnest(ids, targets, methods, vals, times, guarantees, deliveries)
    on conflict (message_id) do nothing;
end $$;

create or replace function persister_acknowledge_message_batch(ids bigint[], n integer, log_level integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids));
    delete from messages where message_id = any(ids);
end $$;

create or replace function persister_update_property_list_batch(
    ids bigint[], lists integer[], op integer, vals varchar[], n integer, log_level integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(lists), cardinality(vals));
    if op = 1 then
        insert into property_lists(object_id, list_id, value)
        select * from unnest(ids, lists, vals) on conflict do nothing;
    elsif op in (0, 2) then
        delete from property_lists t using unnest(ids, lists, vals) v(id, list_id, value)
        where t.object_id = v.id and t.list_id = v.list_id and (op = 2 or t.value = v.value);
    else
        raise exception 'Unknown property operation %', op;
    end if;
end $$;

create or replace function persister_save_manf_schem_attribute(integer, bigint, varchar, double precision)
returns void language plpgsql as $$
begin
    if $1 = 0 then
        delete from manf_schematic_attributes where object_id = $2 and attribute_type = $3;
    else
        insert into manf_schematic_attributes(object_id, attribute_type, value) values ($2, $3, $4)
        on conflict (object_id, attribute_type) do update set value = excluded.value;
    end if;
end $$;

create or replace function persister_save_location(bigint, integer, integer, integer, varchar, varchar,
    double precision, double precision, double precision, double precision)
returns void language plpgsql as $$
begin
    if $4 = 0 then
        insert into location_lists(object_id, list_id, sequence_number, name, scene, x, y, z, radius)
        values ($1, $2, $3, $5, $6, $7, $8, $9, $10) on conflict do nothing;
    elsif $4 = 1 then
        delete from location_lists where object_id = $1 and list_id = $2 and sequence_number = $3;
        -- Shift in a single delete/insert to avoid transient key conflicts
        -- when tuples happen to be stored in reverse sequence order.
        with shifted as (
            delete from location_lists where object_id = $1 and list_id = $2 and sequence_number > $3
            returning *
        )
        insert into location_lists select object_id, list_id, sequence_number - 1, name, scene, x, y, z, radius
            from shifted order by sequence_number;
    elsif $4 = 2 then
        update location_lists set name = $5, scene = $6, x = $7, y = $8, z = $9, radius = $10
        where object_id = $1 and list_id = $2 and sequence_number = $3;
    else
        raise exception 'Unknown location operation %', $4;
    end if;
end $$;

create or replace function persister_save_experience(integer, varchar, bigint)
returns void language sql as $$
    insert into experience_points(object_id, experience_type, points) values ($3, $2, $1)
    on conflict (object_id, experience_type) do update set points = excluded.points
$$;

create or replace function persister_save_battlefield_participants(integer, bigint, bigint)
returns void language plpgsql as $$
begin
    if $1 <> 0 then
        insert into battlefield_participants(region_object_id, character_object_id, faction_id)
        values ($3, $2, $1) on conflict (region_object_id, character_object_id)
        do update set faction_id = excluded.faction_id;
    else
        delete from battlefield_participants where region_object_id = $3 and character_object_id = $2;
    end if;
end $$;

create or replace function persister_save_waypoint(bigint, bigint, integer,
    double precision, double precision, double precision, bigint, integer, varchar, integer, char, char)
returns void language plpgsql as $$
begin
    if $12 = 'N' then
        insert into waypoints(object_id, waypoint_id, appearance_name_crc, location_x, location_y,
            location_z, location_cell, location_scene, name, color, active)
        values ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11)
        on conflict (waypoint_id) do update set appearance_name_crc = $3, location_x = $4, location_y = $5,
            location_z = $6, location_cell = $7, location_scene = $8, name = $9, color = $10, active = $11;
    else
        delete from waypoints where waypoint_id = $2;
    end if;
end $$;

create or replace function persister_delete_demand_container(ids bigint[], reasons integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(reasons));
    update objects t set deleted = case when v.reason = 0
            then (select reason_code from delete_reasons where tag = 'ContainerDeleted')
            else v.reason end,
        load_with = null, deleted_date = current_timestamp
    -- The first delete clears load_with, so later deletes no longer match.
    from (select distinct on (id) id, reason
          from unnest(ids, reasons) with ordinality u(id, reason, seq)
          order by id, seq) v where t.load_with = v.id;
end $$;

create or replace function persister_save_resource_type(ids bigint[], names varchar[], classes varchar[],
    attrs varchar[], seeds varchar[], depleted integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(classes),
        cardinality(attrs), cardinality(seeds), cardinality(depleted));
    insert into resource_types(resource_id, resource_name, resource_class, attributes, fractal_seeds, depleted_timestamp)
    select distinct on (id) id, name, class, attributes, seeds_value, depleted_value
    from unnest(ids, names, classes, attrs, seeds, depleted) with ordinality
        v(id, name, class, attributes, seeds_value, depleted_value, seq)
    order by id, seq desc
    on conflict (resource_id) do update set resource_name = excluded.resource_name,
        resource_class = excluded.resource_class, attributes = excluded.attributes,
        fractal_seeds = excluded.fractal_seeds, depleted_timestamp = excluded.depleted_timestamp;
end $$;

create or replace function persister_save_bounty_hunter_target(ids bigint[], targets bigint[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(targets));
    insert into bounty_hunter_targets(object_id, target_id)
    select distinct on (id) id, target from unnest(ids, targets) with ordinality v(id, target, seq)
    order by id, seq desc
    on conflict (object_id) do update set target_id = excluded.target_id;
    delete from bounty_hunter_targets where target_id = 0;
end $$;

create or replace function persister_subtract_money_from_object(bigint, integer)
returns char language plpgsql as $$
begin
    -- A conditional UPDATE serializes competing purchases. Calculate the
    -- total as bigint even though the two individual balances are int32.
    update objects set bank_balance = greatest(bank_balance - $2, 0),
        cash_balance = cash_balance - greatest($2 - bank_balance, 0)
    where object_id = $1 and $2 >= 0 and bank_balance::bigint + cash_balance >= $2;
    if found then return 'Y'; end if;
    return 'N';
end $$;

create or replace function biography_set_biography(bigint, varchar)
returns void language plpgsql as $$
begin
    if $2 is null then
        delete from biographies where object_id = $1;
    else
        insert into biographies(object_id, biography) values ($1, $2)
        on conflict (object_id) do update set biography = excluded.biography;
    end if;
end $$;

create or replace function biography_get_biography(bigint)
returns table (biography varchar) language sql stable as $$
    select b.biography from biographies b where object_id = $1
$$;
