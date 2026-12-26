-- Regression tests for the PostgreSQL query paths added/changed in C++
-- (LoginServer, serverDatabase, SwgDatabaseServer) plus tricky PG column types.
-- Run with: psql -X -w -v ON_ERROR_STOP=1 -f queries.sql
-- Everything runs inside a single rolled-back transaction.
begin;
set local plpgsql.check_asserts = on;
select loader_ensure_list();

do $queries$
declare
    cid integer;
    src_sid integer := -1890265955;
    dst_sid integer := -2000000001;
    parent_sid integer := 100001;
    child_sid integer := 100002;
    hero bigint := 890000000000001;
    region bigint := 890000000000002;
    wp_id bigint := 890000000000003;
    msg_id bigint := 890000000000004;
    item bigint := 890000000000005;
    house bigint := 890000000000006;
    rec record;
    ts timestamp := timestamp '2026-09-28 14:35:20';
    inserted_count integer;
begin
    -- 1. LoginServer/TaskChangeStationId: login_change_station_id(dst, src)
    cid := login_register_new_cluster('query-test-cluster', '127.0.0.1');
    insert into swg_characters (station_id, cluster_id, character_name, object_id)
        values (src_sid, cid, 'Mover', hero);
    insert into account_reward_events (station_id, event_id)
        values (src_sid, 'evt_move');
    insert into account_reward_items (station_id, item_id)
        values (src_sid, 'item_move');
    perform login_change_station_id(dst_sid, src_sid);
    assert (select count(*) = 1 from swg_characters where station_id = dst_sid and object_id = hero);
    assert (select count(*) = 0 from swg_characters where station_id = src_sid);
    assert (select count(*) = 1 from account_reward_events where station_id = dst_sid and event_id = 'evt_move');
    assert (select count(*) = 1 from account_reward_items where station_id = dst_sid and item_id = 'item_move');

    -- 2. LoginServer/TaskMapAccount: idempotent ON CONFLICT (child_id, parent_id) DO NOTHING
    insert into account_map (parent_id, child_id) values (parent_sid, child_sid)
        on conflict (child_id, parent_id) do nothing;
    insert into account_map (parent_id, child_id) values (parent_sid, child_sid)
        on conflict (child_id, parent_id) do nothing;
    assert (select count(*) = 1 from account_map where parent_id = parent_sid and child_id = child_sid);

    -- 3. serverDatabase/TaskChangeStationId: update players set station_id = $1 where station_id = $2
    -- Also test non-midnight timestamp, double precision edge values, char(1), UTF-8, signed CRC -1.
    insert into objects (
        object_id, object_name, type_id, scene_id, contained_by, load_with, load_contents, deleted,
        x, y, z, player_controlled, object_template_id, script_list
    ) values (
        hero, 'Étoile', 1129465167, 'tatooine', 0, hero, 'Y', 0,
        1e-9, 4.0399, -0.0, 'Y', -1, null
    ), (
        region, 'BFRegion', 0, 'corellia', 0, region, 'N', 0,
        0, 0, 0, 'N', -1, ''
    ), (
        item, 'Widget', 0, 'tatooine', hero, hero, 'Y', 0,
        0, 0, 0, 'N', 100, null
    ), (
        house, 'Shop', 1112885583, 'tatooine', 0, house, 'Y', 0,
        0, 0, 0, 'N', 12, null
    );
    insert into players (character_object, station_id, uc_character_name, character_full_name, create_time, last_login_time)
        values (hero, src_sid, 'ETOILE', 'Étoile', ts, ts);
    update players set station_id = dst_sid where station_id = src_sid;
    assert (select station_id = dst_sid and create_time = ts and last_login_time = ts from players where character_object = hero);
    assert (select x = 1e-9::double precision and y = 4.0399::double precision and z = 0::double precision
                   and player_controlled = 'Y' and object_name = 'Étoile' and object_template_id = -1
            from objects where object_id = hero);
    assert (select nullif(script_list, '') is null from objects where object_id = region);

    -- Populate pg_temp.object_list for loader_* REFCURSOR paths.
    truncate pg_temp.object_list;
    insert into pg_temp.object_list (object_id) values (hero), (region), (item);

    -- 4. serverDatabase/ScriptQueries: loader_load_scripts & persister_clear_scripts
    insert into scripts (object_id, sequence_no, script, detached) values (hero, 0, 'player.base', 0);
    assert (select script = 'player.base' and sequence_no = 0 from loader_load_scripts() where object_id = hero);
    perform persister_clear_scripts(hero);
    assert not exists (select 1 from loader_load_scripts() where object_id = hero);

    -- 5. SwgDatabaseServer/BattlefieldParticipantQuery: save + load + delete
    perform persister_save_battlefield_participants(370444368, hero, region);
    assert (select faction_id = 370444368 from loader_load_battlefield_participants()
            where region_object_id = region and character_object_id = hero);
    perform persister_save_battlefield_participants(0, hero, region);
    assert not exists (select 1 from loader_load_battlefield_participants()
                       where region_object_id = region and character_object_id = hero);

    -- 6. SwgDatabaseServer/ExperienceQuery + TaskConsolidateExperience
    perform persister_save_experience(42, 'combat_ranged', hero);
    perform persister_save_experience(8, 'crafting_artisan', hero);
    assert (select points = 42 from loader_load_experience() where object_id = hero and experience_type = 'combat_ranged');
    assert (select sum(points) = 50 from experience_points where object_id = hero);

    -- 7. SwgDatabaseServer/MessageQuery: NULL call_time & char(1) 'N'
    perform persister_save_message_batch(
        array[msg_id], array[hero], '{onTest}', '{"payload"}', '{NULL}', '{N}', '{0}', 1, 0
    );
    select * into rec from loader_load_messages() where message_id = msg_id;
    assert rec.call_time is null and rec.guaranteed = 'N' and rec.data = 'payload';
    perform persister_acknowledge_message_batch(array[msg_id], 1, 0);
    assert not exists (select 1 from loader_load_messages() where message_id = msg_id);

    -- 8. SwgDatabaseServer/PropertyListQuery: add, remove, and load
    perform persister_update_property_list_batch(array[hero], '{3}', 1, '{A:-1890265955}', 1, 0);
    assert (select value = 'A:-1890265955' from loader_load_property_lists() where object_id = hero and list_id = 3);
    perform persister_update_property_list_batch(array[hero], '{3}', 2, '{NULL}', 1, 0);
    assert not exists (select 1 from loader_load_property_lists() where object_id = hero and list_id = 3);

    -- 9. SwgDatabaseServer/WaypointQuery: NULL color, signed CRC -1, double coords, UTF-8 name
    perform persister_save_waypoint(hero, wp_id, -1, 1e-9, 4.0399, -0.0, 0, 0, 'Étoile Base', null, 'Y', 'N');
    select * into rec from loader_load_waypoint() where waypoint_id = wp_id;
    assert rec.color is null and rec.appearance_name_crc = -1 and rec.name = 'Étoile Base'
           and rec.location_x = 1e-9::double precision and rec.location_y = 4.0399::double precision and rec.active = 'Y';

    -- 10. SwgDatabaseServer/TaskObjectTemplateListUpdater: delete + insert round-trip
    delete from object_templates;
    insert into object_templates (id, name) values (-1, 'object/test/default.iff'), (42, 'object/test/étoile.iff');
    get diagnostics inserted_count = row_count;
    assert inserted_count = 2;
    assert (select name = 'object/test/default.iff' from object_templates where id = -1);

    -- 11. SwgDatabaseServer/CommoditiesSnapshot: insert/update/load/delete round-trip
    perform cm_persister_insert_auction_locations(
        array[house], '{Étoile Bazaar}', array[hero], '{0.125}',
        array[house], '{0}', '{0}', '{0}', '{0}', '{Y}', '{10}', 1
    );
    perform cm_persister_insert_market_auctions(
        array[item], array[hero], array[hero], array[house], '{1}',
        '{250}', '{10}', '{NULL}', '{Étoile Ring}', '{12}', '{ring}', '{10}', '{1}', '{1}', '{-1}', 1
    );
    assert (select location_name = 'Étoile Bazaar' from cm_loader_get_location_list() where location_id = house);
    assert (select item_name = 'ring' from cm_loader_get_auction_list() where item_id = item);
    perform cm_persister_delete_auction_locations(array[house], 1);
    assert not exists (select 1 from cm_loader_get_auction_list() where item_id = item);

    -- 12. serverDatabase/LazyDeleter: purge bulk objects cleanly
    perform lazy_deleter_purge_objects_bulk(array[item, region, house], 3, 0);
    assert not exists (select 1 from objects where object_id in (item, region, house));

    raise notice 'All C++ query regression checks passed.';
end $queries$;
rollback;
