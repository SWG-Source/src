-- Each function implements one server call. Result column order is part of
-- the native API, including the three different character ID representations.
create or replace function login_register_new_cluster(p_name text, p_address text)
returns integer language plpgsql as $$
declare cluster integer;
begin
    -- Serialize the rare MAX(id)+1 operation even on the first registration.
    lock table cluster_list in share row exclusive mode;
    select id into cluster from cluster_list where name = p_name;
    if not found then
        select coalesce(max(id), 0) + 1 into cluster from cluster_list;
        insert into cluster_list (id, name, address, num_characters, secret, locked,
            not_recommended, group_id, online_player_limit, online_free_trial_limit,
            free_trial_can_create_char, online_tutorial_limit)
        values (cluster, p_name, p_address, 0, 'N', 'N', 'N', 1, 2500, 250, 'Y', 350);
    end if;
    return cluster;
end $$;

create or replace function login_get_cluster_list(integer)
returns table (id integer, name varchar, address varchar, port integer, secret char,
    locked char, not_recommended char, account_limit integer, online_player_limit integer,
    online_free_trial_limit integer, free_trial_can_create_char char, online_tutorial_limit integer)
language sql stable as $$
    select c.id, c.name, c.address, c.port, c.secret, c.locked, c.not_recommended,
           l.account_limit, c.online_player_limit, c.online_free_trial_limit,
           c.free_trial_can_create_char, c.online_tutorial_limit
    from cluster_list c cross join default_char_limits l
    where c.group_id = $1 order by c.id
$$;

create or replace function login_get_avatar_list(integer, integer)
returns table (character_name varchar, template_id integer, object_id bigint, cluster_id integer, character_type integer)
language sql stable as $$
    select c.character_name, c.template_id, c.object_id, c.cluster_id, c.character_type
    from swg_characters c join cluster_list l on l.id = c.cluster_id
    where c.station_id = $1 and l.group_id = $2 and c.enabled = 'Y'
    order by c.cluster_id, c.object_id
$$;

create or replace function login_get_only_open_character_slots(integer, integer)
returns table (character_type_id integer, remaining_slots integer) language sql stable as $$
    select d.character_type_id, d.num_slots + coalesce(e.num_extra_slots,0) -
        (select count(*)::integer from swg_characters c
         where c.station_id = $1 and c.cluster_id = $2 and c.enabled = 'Y'
           and c.character_type = d.character_type_id)
    from default_character_slots d left join extra_character_slots e
      on e.character_type_id = d.character_type_id and e.station_id = $1 and e.cluster_id = $2
    order by d.character_type_id
$$;

create or replace function login_get_open_character_slots(integer, integer)
returns table (character_type_id integer, remaining_slots integer) language sql stable as $$
    select s.* from login_get_only_open_character_slots($1, $2) s
    cross join default_char_limits l cross join cluster_list g
    where g.id = $2 and g.num_characters < l.cluster_limit and
          l.account_limit > (select count(*) from swg_characters c where c.enabled = 'Y'
          and (c.station_id = $1 or c.station_id in
          (select case when a.child_id = $1 then a.parent_id else a.child_id end
           from account_map a where a.parent_id = $1 or a.child_id = $1)))
$$;

create or replace function login_is_cluster_at_limit(integer) returns integer language sql stable as $$
    select exists (select from cluster_list c cross join default_char_limits l
                   where c.id = $1 and c.num_characters >= l.cluster_limit)::integer
$$;

create or replace function login_is_account_at_limit(integer) returns integer language sql stable as $$
    select (count(*) >= (select account_limit from default_char_limits))::integer
    from swg_characters c where c.station_id = $1 and c.enabled = 'Y'
    and c.cluster_id not in (select id from cluster_list where name in (
        'Corbantis', 'Europe-Infinity', 'Intrepid', 'Kauri', 'Kettemoor', 'Lowca', 'Naritus',
        'Scylla', 'Tarquinas', 'Tempest', 'Valcyn', 'Wanderhome', 'Japan-Katana', 'Japan-Harla'))
$$;

create or replace function login_create_character(integer, integer, text, bigint, integer, integer)
returns void language plpgsql as $$
begin
    insert into swg_characters (cluster_id, station_id, character_name, object_id, template_id, character_type)
    values ($1, $2, $3, $4, $5, $6) on conflict do nothing;
    if found then
        update cluster_list set num_characters = coalesce(num_characters,0) + 1 where id = $1;
    else
        update swg_characters set object_id = $4, template_id = $5, character_type = $6
        where cluster_id = $1 and station_id = $2 and character_name = $3;
    end if;
end $$;

create or replace function login_delete_character(integer, bigint, integer)
returns void language plpgsql as $$
begin
    delete from swg_characters where cluster_id = $1 and object_id = $2 and station_id = $3;
    if found then
        update cluster_list set num_characters = greatest(0, num_characters-1) where id = $1;
    end if;
end $$;

create or replace function login_rename_character(integer, bigint, text)
returns void language sql as $$
    update swg_characters set character_name = $3 where cluster_id = $1 and object_id = $2
$$;

create or replace function login_restore_character(integer, integer, text, bigint, integer, integer)
returns integer language plpgsql as $$
declare slots integer;
begin
    insert into swg_characters (cluster_id, station_id, character_name, object_id, template_id, character_type)
    values ($1, $2, $3, $4, $5, $6) on conflict do nothing;
    if found then
        update cluster_list set num_characters = coalesce(num_characters,0) + 1 where id = $1;
    end if;
    select d.num_slots + coalesce(e.num_extra_slots,0) into slots
    from default_character_slots d left join extra_character_slots e
        on e.station_id = $2 and e.cluster_id = $1 and e.character_type_id = d.character_type_id
    where d.character_type_id = $6;
    if not found then return 3; end if;
    if (select count(*) from swg_characters c join cluster_list g on g.id = c.cluster_id
        where c.station_id = $2 and c.character_type = $6 and c.enabled = 'Y'
        and g.name not in ('Corbantis', 'Europe-Infinity', 'Intrepid', 'Kauri', 'Kettemoor',
            'Lowca', 'Naritus', 'Scylla', 'Tarquinas', 'Tempest', 'Valcyn', 'Wanderhome',
            'Japan-Katana', 'Japan-Harla')) > slots then return 2; end if;
    return 1;
end $$;

create or replace function login_set_character_slots(integer, integer, integer, integer)
returns void language sql as $$
    insert into extra_character_slots (cluster_id, station_id, character_type_id, num_extra_slots)
    values ($1,$2,$3,$4) on conflict (station_id,cluster_id,character_type_id)
    do update set num_extra_slots = excluded.num_extra_slots
$$;

create or replace function login_set_character_type(integer, integer, bigint, integer)
returns void language sql as $$
    update swg_characters set character_type = $4 where cluster_id = $1 and station_id = $2 and object_id = $3
$$;

create or replace function login_has_extra_character_slot(integer, integer)
returns integer language sql stable as $$
    select greatest(0, sum(num_extra_slots))::integer from extra_character_slots
    where station_id = $1 and character_type_id = $2
$$;

create or replace function login_toggle_disable_character(integer, bigint, integer, text)
returns void language sql as $$
    update swg_characters set enabled = $4 where cluster_id = $1 and object_id = $2 and station_id = $3
$$;

create or replace function login_enable_disable_character(integer, bigint, text)
returns integer language plpgsql as $$
begin
    update swg_characters set enabled = $3 where station_id = $1 and object_id = $2;
    return case when found then 1 else 2 end;
end $$;

create or replace function login_get_completed_tutorial(integer)
returns setof char language plpgsql as $$
begin
    insert into account_info (station_id, completed_tutorial) values ($1, 'N') on conflict do nothing;
    return query select completed_tutorial from account_info where station_id = $1;
end $$;

create or replace function login_toggle_completed_tutorial(integer, text)
returns void language sql as $$
    update account_info set completed_tutorial = $2 where station_id = $1
$$;

create or replace function login_get_consumed_reward_events(integer)
returns table (event_id varchar, cluster_id integer, character_id bigint) language sql stable as $$
    select r.event_id, r.cluster_id, r.character_id from account_reward_events r where station_id = $1
$$;

create or replace function login_get_claimed_reward_items(integer)
returns table (item_id varchar, cluster_id integer, character_id bigint) language sql stable as $$
    select r.item_id, r.cluster_id, r.character_id from account_reward_items r where station_id = $1
$$;

-- Retrying a claim is allowed only for the original character and galaxy.
create or replace function login_consume_reward_event(integer, bigint, integer, text)
returns integer language plpgsql as $$
begin
    insert into account_reward_events (station_id, character_id, cluster_id, event_id, date_consumed)
    values ($1, $2, $3, $4, current_timestamp) on conflict do nothing;
    return exists (select from account_reward_events where station_id = $1 and character_id = $2
                   and cluster_id = $3 and event_id = $4)::integer;
end $$;

create or replace function login_claim_reward_item(integer, bigint, integer, text)
returns integer language plpgsql as $$
begin
    insert into account_reward_items (station_id, character_id, cluster_id, item_id, date_claimed)
    values ($1, $2, $3, $4, current_timestamp) on conflict do nothing;
    return exists (select from account_reward_items where station_id = $1 and character_id = $2
                   and cluster_id = $3 and item_id = $4)::integer;
end $$;

create or replace function login_get_feature_id_transactions(integer, integer, bigint)
returns table (item_id varchar, count integer) language sql stable as $$
    select f.item_id, f.count from feature_id_transactions f
    where station_id = $1 and cluster_id = $2 and character_id = $3
$$;

create or replace function login_update_feature_id_transaction(integer, integer, bigint, text, integer)
returns integer language sql as $$
    insert into feature_id_transactions (station_id, cluster_id, character_id, item_id, count, date_updated)
    values ($1,$2,$3,$4,$5,current_timestamp)
    on conflict (station_id,cluster_id,character_id,item_id)
    do update set count = feature_id_transactions.count + excluded.count, date_updated = excluded.date_updated;
    select 1
$$;

create or replace function login_change_station_id(integer, integer)
returns void language sql as $$
    update swg_characters set station_id = $1 where station_id = $2;
    update account_reward_events set station_id = $1 where station_id = $2;
    update account_reward_items set station_id = $1 where station_id = $2
$$;
