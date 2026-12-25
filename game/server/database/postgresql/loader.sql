-- Keep column order in sync with the query bindColumns() methods.
create or replace function loader_load_manf_schematic_attributes()
returns setof manf_schematic_attributes language sql stable as $$
    select t.* from pg_temp.object_list join manf_schematic_attributes t using (object_id)
$$;

create or replace function loader_load_scripts()
returns table (object_id bigint, script varchar, sequence_no integer) language sql stable as $$
    select t.object_id, t.script, t.sequence_no from pg_temp.object_list join scripts t using (object_id)
$$;

create or replace function loader_load_object_variables()
returns table (object_id bigint, name_id integer, type integer, value varchar) language sql stable as $$
    select t.object_id, t.name_id, t.type, t.value
    from pg_temp.object_list join object_variables t using (object_id)
    where coalesce(t.detached, 0) = 0
$$;

create or replace function loader_load_property_lists()
returns setof property_lists language sql stable as $$
    select t.* from pg_temp.object_list join property_lists t using (object_id)
$$;

create or replace function loader_load_experience()
returns setof experience_points language sql stable as $$
    select t.* from pg_temp.object_list join experience_points t using (object_id)
$$;

create or replace function loader_load_battlefield_participants()
returns setof battlefield_participants language sql stable as $$
    select t.* from pg_temp.object_list l join battlefield_participants t on t.region_object_id = l.object_id
$$;

create or replace function loader_load_messages()
returns table (target bigint, message_id bigint, method varchar, data varchar,
               call_time integer, guaranteed char, delivery_type integer) language sql stable as $$
    select m.target, m.message_id, m.method, m.data, m.call_time, m.guaranteed, m.delivery_type
    from pg_temp.object_list l join messages m on m.target = l.object_id
$$;

create or replace function loader_load_location()
returns setof location_lists language sql stable as $$
    select t.* from pg_temp.object_list join location_lists t using (object_id)
$$;

create or replace function loader_load_waypoint()
returns setof waypoints language sql stable as $$
    select t.* from pg_temp.object_list join waypoints t using (object_id)
$$;

create or replace function loader_load_resource_types()
returns setof resource_types language sql stable as $$ select * from resource_types $$;

create or replace function loader_load_bounty_hunter_targets()
returns setof bounty_hunter_targets language sql stable as $$
    select * from bounty_hunter_targets where target_id <> 0
$$;

create or replace function objvar_names_get_name_list()
returns setof object_variable_names language sql stable as $$ select * from object_variable_names $$;

create or replace function objvar_names_add_name(integer, varchar)
returns void language sql as $$ insert into object_variable_names(id, name) values ($1, $2) $$;

create or replace function loader_get_character_name_list()
returns table (character_object bigint, station_id integer, uc_character_name varchar,
    character_full_name varchar, create_time bigint, last_login_time bigint)
language plpgsql as $$
begin
    delete from players p where not exists (select 1 from objects o where o.object_id = p.character_object);
    return query select p.character_object, p.station_id, p.uc_character_name, p.character_full_name,
        floor(extract(epoch from p.create_time))::bigint, floor(extract(epoch from p.last_login_time))::bigint
        from players p;
end $$;

create or replace view character_view as
select p.station_id, p.character_object, o.object_template_id, o.scene_id, o.object_name,
       root.object_id as container, root.x, root.y, root.z
from players p join objects o on p.character_object = o.object_id
left join lateral (
    with recursive ancestors as (
        select o.object_id, o.contained_by, o.x, o.y, o.z
        union
        select t.object_id, t.contained_by, t.x, t.y, t.z
        from ancestors a join objects t on t.object_id = a.contained_by where a.contained_by <> 0
    )
    select * from ancestors where contained_by = 0
) root on true
where o.deleted = 0;

create or replace function loader_get_characters(integer)
returns table (character_object bigint, object_template_id integer, scene_id varchar,
    object_name varchar, container bigint, x double precision, y double precision, z double precision)
language sql stable as $$
    select character_object, object_template_id, scene_id, object_name, container, x, y, z
    from character_view where station_id = $1
$$;

create or replace function loader_verify_character(p_station_id integer, p_character_id bigint, p_gold_schema text)
returns table (approved char, character_name varchar, scene_id varchar, container_id bigint,
               x double precision, y double precision, z double precision, containment_check integer)
language plpgsql as $$
declare
    player record;
    ancestor record;
    visited bigint[];
    parent_id bigint;
    valid_location boolean := true;
begin
    approved := 'N';
    containment_check := 3;
    select o.object_id, o.object_name, o.scene_id, o.contained_by, o.x, o.y, o.z,
           c.ws_x, c.ws_y, c.ws_z into player
    from players p join objects o on o.object_id = p.character_object
    join creature_objects c on c.object_id = o.object_id
    where p.station_id = p_station_id and p.character_object = p_character_id and o.deleted = 0;
    if not found then
        return next;
        return;
    end if;
    approved := 'Y';
    character_name := player.object_name;
    scene_id := player.scene_id;
    container_id := player.object_id;
    x := player.x;
    y := player.y;
    z := player.z;
    visited := array[p_character_id];
    -- Match Oracle's two checks in one walk. Check the entire chain for
    -- loops, even past a different scene or another player. Only an
    -- unbroken chain of non-player parents in this scene can supply a
    -- world location. Never repair an unauthenticated character.
    parent_id := player.contained_by;
    while parent_id <> 0 loop
        if parent_id = any(visited) then
            update objects set contained_by = 0 where object_id = p_character_id;
            perform admin_fix_load_with(p_character_id, p_character_id);
            containment_check := 4;
            exit;
        end if;
        select t.object_id, t.contained_by, t.scene_id, t.player_controlled, t.x, t.y, t.z
            into ancestor from objects t where t.object_id = parent_id;
        exit when not found;
        valid_location := valid_location and ancestor.scene_id = player.scene_id
                          and ancestor.player_controlled = 'N';
        if valid_location and ancestor.contained_by = 0 then
            container_id := ancestor.object_id;
            x := ancestor.x;
            y := ancestor.y;
            z := ancestor.z;
        end if;
        visited := array_append(visited, ancestor.object_id);
        parent_id := ancestor.contained_by;
    end loop;
    -- Static parents in the optional gold schema are looked up from the
    -- original parent, never from a later link in the live world's chain.
    if player.contained_by <> 0 and container_id = p_character_id and containment_check = 3
            and nullif(p_gold_schema, '') is not null then
        execute format('with recursive parents as (
            select object_id, contained_by, x, y, z from %1$I.objects where object_id = $1
            union select o.object_id, o.contained_by, o.x, o.y, o.z
            from %1$I.objects o join parents p on p.contained_by = o.object_id)
            select * from parents where contained_by = 0', rtrim(p_gold_schema, '.'))
            into ancestor using player.contained_by;
        if ancestor.object_id is not null then
            container_id := ancestor.object_id;
            x := ancestor.x;
            y := ancestor.y;
            z := ancestor.z;
        end if;
    end if;
    if player.ws_x is not null then
        x := player.ws_x;
        y := player.ws_y;
        z := player.ws_z;
    end if;
    update players set last_login_time = current_timestamp
    where station_id = p_station_id and character_object = p_character_id;
    return next;
end $$;
