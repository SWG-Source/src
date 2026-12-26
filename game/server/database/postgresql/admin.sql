-- Propagate the load root through a containment tree. A demand-loaded
-- container inherits its parent's root for itself and starts a new root for
-- its contents. Bound recursion even when reading damaged legacy saves.
create or replace function admin_fix_load_with_depth(root_id bigint, load_id bigint, max_depth integer)
returns void language sql as $$
    with recursive tree(id, current_root, child_root, depth) as (
        select o.object_id, load_id, case when o.load_contents = 'N' then root_id else load_id end, 0
        from objects o where o.object_id = root_id
        union all
        select o.object_id,
            case when o.deleted <> 0 then null when o.player_controlled = 'Y' then o.object_id else t.child_root end,
            case when o.deleted <> 0 then null
                 when o.player_controlled = 'Y' or (o.load_contents = 'N' and t.child_root is not null) then o.object_id
                 else t.child_root end, t.depth + 1
        from tree t join objects o on o.contained_by = t.id
        where max_depth = -1 or t.depth < max_depth
    ) cycle id set cyclic using path
    update objects o set load_with = t.current_root from tree t
    where o.object_id = t.id and not t.cyclic and o.load_with is distinct from t.current_root
$$;

create or replace function admin_fix_load_with(bigint, bigint)
returns void language sql as $$ select admin_fix_load_with_depth($1, $2, -1) $$;

create or replace function admin_player_container(player_id bigint, template integer)
returns bigint language sql stable as $$
    select case when count(*) = 1 then max(object_id) end from objects
    where contained_by = player_id and object_template_id = template and deleted = 0
$$;

create or replace function admin_move_to_container_depth(item bigint, container bigint, load_id bigint, depth integer)
returns void language plpgsql as $$
begin
    if container is null then return; end if;
    update objects set contained_by = container, load_with = load_id, x = 0, y = 0, z = 0, node_x = 0, node_z = 0
    where object_id = item;
    delete from market_auctions where item_id = item;
    perform admin_fix_load_with_depth(item, load_id, depth);
end $$;

create or replace function admin_move_to_container(bigint, bigint, bigint)
returns void language sql as $$
    select admin_move_to_container_depth($1, $2, $3, -1)
$$;

create or replace function admin_move_to_player(bigint, bigint)
returns void language sql as $$
    select admin_move_to_container($1, admin_player_container($2, 2007924155), $2)
$$;

create or replace function admin_move_to_player_bank(bigint, bigint)
returns void language plpgsql as $$
declare
    bank bigint := admin_player_container($2, -172438875);
begin
    perform admin_move_to_container($1, bank, bank);
end $$;

create or replace function admin_move_to_player_datapad(bigint, bigint, integer)
returns void language sql as $$
    select admin_move_to_container_depth($1, admin_player_container($2, -1783727815), $2, $3)
$$;

-- Return the original command parser's status codes for protected slots,
-- structures, ships and player objects.
create or replace function admin_move_item_to_player(item bigint, player_id bigint)
returns integer language plpgsql as $$
declare
    template integer;
    parent bigint;
    inventory bigint;
    restricted integer;
begin
    select object_template_id, contained_by into template, parent from objects where object_id = item;
    if not found then return 3; end if;
    if admin_player_container(item, -640104330) is not null then return 5; end if;
    restricted := array_position(array[2007924155, -1436615854, -1783727815, -172438875,
                                       2131722719, -640104330, -1388112109, -1324492681], template);
    if restricted is not null then return 5 + restricted; end if;
    if exists(select 1 from objects where object_id = parent and object_template_id = -1783727815) then
        return 14;
    end if;
    if exists(select 1 from building_objects where object_id = item) then return 15; end if;
    if exists(select 1 from installation_objects where object_id = item) then return 16; end if;
    if exists(select 1 from ship_objects where object_id = item) then return 17; end if;
    inventory := admin_player_container(player_id, 2007924155);
    if inventory is null then return 2; end if;
    perform admin_move_to_container(item, inventory, player_id);
    return 1;
end $$;

create or replace function admin_restore_character(id bigint)
returns table (result integer, character_name varchar, account integer, template_id integer)
language plpgsql as $$
begin
    select o.object_name, p.station_id, o.object_template_id into character_name, account, template_id
    from players p join objects o on p.character_object = o.object_id where o.object_id = id;
    if not found then
        result := 2;
    else
        with recursive contents(oid) as (
            select id
            union
            select o.object_id from objects o join contents c on o.contained_by = c.oid
            where o.deleted = (select d.reason_code from delete_reasons d where tag = 'CharacterDeleted')
        )
        update objects set deleted = 0, deleted_date = null where object_id in (select oid from contents);
        result := 1;
    end if;
    return next;
end $$;

create or replace function admin_restore_house(id bigint)
returns integer language plpgsql as $$
begin
    if not exists(select 1 from objects where contained_by = id) then return 3; end if;
    update objects set deleted = 0, deleted_date = null, bank_balance = bank_balance + 1000
        where object_id = id and deleted <> 0;
    if not found then return 2; end if;
    update tangible_objects set damage_taken = 0 where object_id = id;
    with recursive contents(oid) as (
        select id
        union
        select o.object_id from objects o join contents c on o.contained_by = c.oid
    )
    update objects set deleted = 0, deleted_date = null where object_id in (select oid from contents)
        and deleted in (select reason_code from delete_reasons where tag in ('House', 'ContainerDeleted'));
    perform admin_fix_load_with(id, id);
    return 1;
end $$;

create or replace function admin_undelete_item(id bigint)
returns integer language plpgsql as $$
declare
    item objects%rowtype;
    root_id bigint;
    status integer;
begin
    select * into item from objects where object_id = id;
    if not found then return 2; end if;
    if coalesce(item.deleted, 0) = 0 and item.deleted_date is null then return 1; end if;
    if item.type_id = 1112885583 then
        status := admin_restore_house(id);
        return case when status = 1 then 4 else status end;
    end if;
    if item.type_id = 1129465167 and exists(select 1 from players where character_object = id) then
        return (select result from admin_restore_character(id));
    end if;
    with recursive contents(oid) as (
        select id
        union
        select o.object_id from objects o join contents c on o.contained_by = c.oid
    )
    update objects set deleted = 0, deleted_date = null where object_id in (select oid from contents);
    with recursive ancestors(oid, parent, demand, depth) as (
        select item.object_id, item.contained_by, item.load_contents, 0
        union all
        select o.object_id, o.contained_by, o.load_contents, a.depth + 1 from ancestors a
        join objects o on o.object_id = a.parent where a.parent <> 0
    ) cycle oid set cyclic using path
    select oid into root_id from ancestors where parent = 0 or demand = 'N' order by depth limit 1;
    perform admin_fix_load_with(id, coalesce(root_id, id));
    if item.type_id in (1212763727, 1229869903, 1296649807) then return 4; end if;
    return 1;
end $$;

create or replace function custserv_procs_get_characters_for_account(integer)
returns table (character_object bigint, uc_character_name varchar) language sql stable as $$
    select character_object, uc_character_name from players where station_id = $1
$$;

create or replace function custserv_procs_get_deleted_items(bigint, integer)
returns table (object_id bigint, name_string_table varchar, name_string_text varchar, object_name varchar)
language sql stable as $$
    select o.object_id, o.name_string_table, o.name_string_text, o.object_name
    from objects o where o.deleted > 0 and (
        exists (select 1 from tangible_objects t where t.owner_id = $1 and t.object_id = o.object_id)
        or o.contained_by = admin_player_container($1, -1783727815))
    order by o.deleted_date desc, o.object_id limit 20 offset 20 * $2
$$;

create or replace function custserv_procs_get_structures(bigint)
returns table (object_id bigint, x double precision, y double precision, z double precision,
               scene_id varchar, object_template varchar, deleted integer) language sql stable as $$
    select o.object_id, o.x, o.y, o.z, o.scene_id, o.name_string_text, o.deleted
    from objects o join tangible_objects t using (object_id) where t.owner_id = $1
    and (exists (select 1 from building_objects b where b.object_id = o.object_id)
         or exists (select 1 from installation_objects i where i.object_id = o.object_id))
$$;

create or replace function custserv_procs_get_player_id(varchar)
returns table (character_object bigint, station_id integer) language sql stable as $$
    select character_object, station_id from players where upper(uc_character_name) = upper($1)
$$;

create or replace function custserv_procs_move_player(bigint, double precision, double precision, double precision, varchar)
returns void language sql as $$
    update objects set x = $2, y = $3, z = $4, scene_id = $5 where object_id = $1
$$;

create or replace function custserv_procs_undelete_item(bigint, bigint, integer)
returns void language plpgsql as $$
begin
    if admin_undelete_item($2) in (1, 4) and $3 > 0 then perform admin_move_item_to_player($2, $1); end if;
end $$;

create or replace function loader_get_contents(bigint)
returns setof bigint language sql stable as $$
    select object_id from objects where contained_by = $1 and deleted = 0 and player_controlled = 'N'
$$;
