-- A pooled worker can receive an unrelated job immediately after commit.
-- Exercise list isolation in the same physical connection.
set plpgsql.check_asserts = on;
begin;
select loader_ensure_list();
insert into pg_temp.object_list values (1, 1);
commit;

begin;
do $test$
declare
    owner_id constant bigint := 9007199254740989;
    house constant bigint := owner_id + 1;
    vendor constant bigint := owner_id + 2;
    orphan constant bigint := owner_id + 3;
    sid constant integer := -2147483647;
    block record;
begin
    assert not exists (select * from pg_temp.object_list);
    insert into free_object_ids values (1, 9);
    select * into block from objectidmanager_get_ids(7);
    assert block.actual_count = 9 and block.block_start_id = 1 and block.block_end_id = 9;
    insert into free_object_ids values (10,16);
    assert objectidmanager_get_contiguous_ids(6) = 10;
    assert (select start_id = 16 from free_object_ids where end_id = 16);
    assert objectidmanager_get_single_id() = 16;
    assert not exists (select 1 from free_object_ids where end_id is not null);

    insert into account_extract (user_id,status,status_desc,close_date)
        values (2147483649,42,'expired',current_timestamp - interval '7 days');
    perform purge_process_update_account_list('account_extract');
    assert (select purge_phase = 0 from purge_accounts where station_id = sid);
    update statuses set do_purge = 'Y', reviewed = 'Y' where id = 42;
    perform purge_process_update_account_list('account_extract');
    assert (select purge_phase = 1 from purge_accounts where station_id = sid);
    assert purge_process_get_account_for_purge(1,8) is null;
    assert purge_process_get_account_for_purge(1,2) = sid;
    assert purge_process_get_account_for_purge(1,2) is null;
    perform purge_process_set_purge_status(sid,2);
    assert (select purge_phase = 2 and purge_lock is null from purge_accounts where station_id = sid);
    update account_extract set status = 43, status_desc = 'active';
    perform purge_process_update_account_list('account_extract');
    assert (select purge_phase = 0 and purge_start_date is null from purge_accounts where station_id = sid);
    begin
        insert into account_extract(user_id) values (4294967296);
        perform purge_process_update_account_list('account_extract');
        raise exception 'Invalid external account ID was accepted';
    exception when raise_exception then
        if sqlerrm not like 'Invalid station ID in %' then raise; end if;
    end;

    perform station_players_update_character('test', owner_id, 'Pilot', null, 1.5, 2, 3,
        'tatooine', 10, 20, 'pilot.iff', sid, 0, 2000, 1000, 2);
    perform station_players_update_character('test', owner_id, null, null, null, null, null,
        null, 30, null, null, null, null, null, null, null);
    assert (select cash_balance = 30 and character_name = 'Pilot' and station_id = sid
            from character_profile where character_id = owner_id and cluster_name = 'test');

    insert into players(character_object,station_id,uc_character_name) values (owner_id,sid,'PILOT');
    insert into objects(object_id,contained_by,deleted,type_id,object_template_id,script_list) values
        (owner_id,0,0,1129465167,1,null), (house,0,0,1112885583,2,null),
        (vendor,house,0,0,3,'terminal.vendor:'), (orphan,9999999999,0,0,4,null);
    insert into tangible_objects(object_id,owner_id) values (house,owner_id), (vendor,owner_id);
    assert (select object_id = house from datalookup_get_structures_for_purge(sid));
    assert (select object_id = vendor from datalookup_get_vendors_for_purge(sid));
    assert (select character_object = owner_id from custserv_procs_get_player_id('pilot'));
    perform custserv_procs_move_player(owner_id,1,2,3,'naboo');
    assert (select scene_id = 'naboo' and y = 2 from objects where object_id = owner_id);
    assert data_cleanup_orphaned_object_cleanup() = 1;
    assert (select deleted = 7 from objects where object_id = orphan);
    assert data_cleanup_vendor_object_cleanup() = 0;
    insert into tangible_objects(object_id) values (123456);
    assert data_cleanup_broken_object_cleanup() = 1;
    insert into object_variable_names(id,name) values (123456,'unreferenced');
    assert data_cleanup_object_variable_name_cleanup() = 1;
    assert data_cleanup_market_attributes_cleanup() = 0;

    for i in 1..101 loop
        perform data_cleanup_grant_experience(owner_id, 'xp');
    end loop;
    assert (select * from data_cleanup_getobjectswithexpmessages()) = owner_id;
    assert (select count(*) from data_cleanup_getexperiencegrants(owner_id)) = 101;
    perform data_cleanup_delete_experience(owner_id);
    assert not exists (select 1 from data_cleanup_getexperiencegrants(owner_id));
    perform data_cleanup_grant_experience(123456,'xp');
    assert data_cleanup_messages_cleanup() = 1;
    perform data_cleanup_run_fix_bad_cells();
    perform data_cleanup_run_cleanup();
    assert not exists (select 1 from messages);

    -- World chunks include ordinary descendants but exclude players,
    -- deleted rows, adjacent chunks and the contents of a closed container.
    insert into objects(object_id,contained_by,deleted,scene_id,node_x,node_z,player_controlled,load_contents,load_with)
    values (1,0,0,'tutorial',-4,7,'N','Y',1),
           (2,1,0,'tutorial',-4,7,'N','N',1),
           (3,2,0,'tutorial',-4,7,'N','Y',2),
           (4,1,0,'tutorial',-4,7,'Y','Y',4),
           (5,0,1,'tutorial',-4,7,'N','Y',1),
           (6,0,0,'tutorial',-3,7,'N','Y',6);
    assert loader_load_chunk_object_list('tutorial', -4, 7) = 2;
    assert (select container_level = 1 from loader_load_object() where object_id = 1);
    assert (select container_level = 2 from loader_load_object() where object_id = 2);
    assert (select count(*) = 2 from loader_load_object());
    assert loader_load_chunk_object_list('tutorial', -4, 7) = 0;
    delete from pg_temp.object_list;
    perform loader_locate_contents(2);
    assert (select object_id = 3 and container_level = 100 from loader_load_object());
    delete from pg_temp.object_list;
    perform loader_locate_contained_object(1,2);
    assert (select count(*) = 2 from loader_load_object());
    delete from pg_temp.object_list;
    assert loader_locate_by_loadwith_batch('{1,2}', 2) = 3;
    perform admin_move_to_container(2,6,6);
    assert (select load_with = 6 and contained_by = 6 from objects where object_id = 2);
    assert (select load_with = 2 from objects where object_id = 3);
    perform persister_delete_demand_container('{2}', '{0}', 1);
    assert (select deleted = 7 and load_with is null from objects where object_id = 3);
end $test$;
rollback;
