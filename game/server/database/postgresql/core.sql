-- Functions used by the queue workers. Do not commit here. The worker owns
-- the entire transaction, including every batch that makes up one snapshot.
create or replace function swg_check_batch(n integer, variadic sizes integer[])
returns void language plpgsql immutable as $$
begin
    if n is null or n < 0 or array_position(sizes, null) is not null or n <> any(sizes) then
        raise exception 'Inconsistent SWG batch, expected % rows, received %', n, sizes;
    end if;
end $$;

-- UPDATE ... FROM chooses only one matching source row. ON CONFLICT
-- cannot update the same row twice. Only split batches that need ordering.
create or replace function swg_repeated_ids(ids bigint[])
returns boolean language sql immutable strict as $$
    select cardinality(ids) > 1 and exists (
        select from unnest(ids) v(id) group by id having count(*) > 1
    )
$$;

create or replace function loader_get_version_number()
returns table (version_number integer, min_version_number integer) language sql stable as $$
    select v.version_number, v.min_version_number from version_number v
$$;

create or replace function serverclock_get_last_save_time()
returns integer language sql stable as $$ select last_save_time from clock $$;

create or replace function persister_set_clock(p_time integer)
returns void language sql as $$
    update clock set last_save_time = p_time, last_save_timestamp = current_timestamp
$$;

-- A restored world can contain finite blocks. Hand out a whole recycled
-- block first, then atomically advance the single open-ended range. The
-- UPDATE locks the allocator row until the requesting transaction commits.
create or replace function objectidmanager_get_ids(requested integer)
returns table (actual_count integer, block_start_id bigint, block_end_id bigint)
language plpgsql as $$
begin
    if requested is null or requested < 1 then
        raise exception 'Invalid number of object IDs requested (%)', requested;
    end if;
    delete from free_object_ids
    where start_id = (select start_id from free_object_ids where end_id is not null
                      order by start_id limit 1 for update skip locked)
    returning start_id, end_id into block_start_id, block_end_id;
    if not found then
        update free_object_ids set start_id = start_id + requested where end_id is null
        returning start_id - requested, start_id - 1 into strict block_start_id, block_end_id;
    end if;
    actual_count := block_end_id - block_start_id + 1;
    return next;
end $$;

create or replace function objectidmanager_get_contiguous_ids(requested integer)
returns bigint language plpgsql as $$
declare
    first_id bigint;
    last_id bigint;
begin
    if requested is null or requested < 1 then
        raise exception 'Invalid number of contiguous IDs requested (%)', requested;
    end if;
    -- A rebuilt Oracle freelist can have gaps below the high water mark.
    -- Consume only the requested prefix and leave the remainder available.
    select start_id, end_id into first_id, last_id from free_object_ids
        where end_id is not null and end_id - start_id + 1 >= requested
        order by start_id limit 1 for update skip locked;
    if found then
        if last_id - first_id + 1 = requested then
            delete from free_object_ids where start_id = first_id;
        else
            update free_object_ids set start_id = start_id + requested where start_id = first_id;
        end if;
        return first_id;
    end if;
    update free_object_ids set start_id = start_id + requested where end_id is null
    returning start_id - requested into strict first_id;
    return first_id;
end $$;

create or replace function objectidmanager_get_single_id()
returns bigint language sql as $$ select objectidmanager_get_contiguous_ids(1) $$;

-- Create once per physical session. ON COMMIT DELETE ROWS allows several
-- locator calls in one snapshot and prevents leaking the list to the next
-- task on a pooled connection. The install transaction also validates all
-- generated projection lists against this table.
create or replace function loader_ensure_list()
returns void language plpgsql as $$
begin
    if to_regclass('pg_temp.object_list') is null then
        create temporary table object_list (
            object_id bigint primary key,
            container_level integer
        ) on commit delete rows;
    end if;
end $$;
select loader_ensure_list();

create or replace function loader_locate_player(p_object_id bigint)
returns integer language plpgsql as $$
declare
    n integer;
begin
    perform loader_ensure_list();
    insert into pg_temp.object_list
        select object_id, 100 from objects where load_with = p_object_id and deleted = 0
        on conflict do nothing;
    get diagnostics n = row_count;
    return n;
end $$;

create or replace function loader_locate_universe()
returns void language plpgsql as $$
begin
    perform loader_ensure_list();
    insert into pg_temp.object_list(object_id)
        select object_id from objects join universe_objects using (object_id)
        where deleted = 0 on conflict do nothing;
end $$;

create or replace function loader_locate_contents(p_container_id bigint)
returns void language plpgsql as $$
begin
    perform loader_locate_player(p_container_id);
end $$;

create or replace function loader_locate_by_loadwith_batch(ids bigint[], n integer)
returns integer language plpgsql as $$
declare
    rows_found integer;
begin
    perform swg_check_batch(n, cardinality(ids));
    perform loader_ensure_list();
    insert into pg_temp.object_list(object_id)
        select object_id from objects where load_with = any(ids) and deleted = 0
        on conflict do nothing;
    get diagnostics rows_found = row_count;
    return rows_found;
end $$;

create or replace function loader_locate_contained_object(p_container_id bigint, p_object_id bigint)
returns void language plpgsql as $$
begin
    perform loader_ensure_list();
    with recursive contents(id) as (
        select object_id from objects where object_id = p_object_id
            and contained_by = p_container_id and deleted = 0
        union
        select o.object_id from objects o join contents c on o.contained_by = c.id
            where o.deleted = 0
    )
    insert into pg_temp.object_list select id, 100 from contents on conflict do nothing;
end $$;

-- GetChunkQuery binds integer coordinates. Match the leading columns of
-- chunk_idx so the planner can seek straight to the requested node.
create or replace function loader_load_chunk_object_list(p_scene_id varchar, p_node_x integer, p_node_z integer)
returns integer language plpgsql as $$
declare
    n integer;
begin
    perform loader_ensure_list();
    with recursive contents(id, load_contents, depth) as (
        select object_id, load_contents, 1 from objects
        where node_x = p_node_x and node_z = p_node_z and scene_id = p_scene_id
            and deleted = 0 and contained_by = 0 and player_controlled = 'N'
        union all
        select o.object_id, o.load_contents, c.depth + 1
        from objects o join contents c on o.contained_by = c.id
        where o.deleted = 0 and o.player_controlled = 'N' and c.load_contents = 'Y'
    ) cycle id set cyclic using path
    insert into pg_temp.object_list select id, depth from contents where not cyclic on conflict do nothing;
    get diagnostics n = row_count;
    return n;
end $$;

create or replace function loader_locate_structure(p_object_id bigint)
returns table (x double precision, z double precision, scene_id varchar, is_found integer)
language sql stable as $$
    select o.x, o.z, o.scene_id, (o.object_id is not null)::integer
    from (values (p_object_id)) request(id) left join objects o on o.object_id = request.id
        and o.deleted = 0 and o.type_id in (1112885583, 1212763727, 1229869903, 1296649807)
$$;
