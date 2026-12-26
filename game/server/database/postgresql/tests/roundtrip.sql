-- Run with psql -X -v ON_ERROR_STOP=1 on a disposable schema after manage.sh.
-- Enable assertions explicitly for the life of the test transaction.
begin;
set local plpgsql.check_asserts = on;
select loader_ensure_list();

do $test$
declare
    cid integer;
    hero bigint := 880000000000001;
    cell bigint := hero + 1;
    house bigint := hero + 2;
    bag bigint := hero + 3;
    item bigint := hero + 4;
    sid integer := -2147483647;
    verify record;
    ids record;
begin
    cid := login_register_new_cluster('postgres-test', '127.0.0.1');
    assert cid = login_register_new_cluster('postgres-test', '127.0.0.1');
    assert exists(select 1 from login_get_cluster_list(1) where id = cid);
    perform login_create_character(cid, sid, 'Pilot', hero, -1890265955, 1);
    perform login_create_character(cid, sid, 'Pilot', hero, -1890265955, 1);
    assert (select num_characters = 1 from cluster_list where id = cid);
    assert (select object_id = hero and template_id = -1890265955 from login_get_avatar_list(sid, 1));
    assert (select completed = 'N' from login_get_completed_tutorial(sid) as completed);
    perform login_toggle_completed_tutorial(sid, 'Y');
    assert (select completed = 'Y' from login_get_completed_tutorial(sid) as completed);
    perform login_set_character_slots(cid, sid, 1, 3);
    assert (select remaining_slots from login_get_open_character_slots(sid,cid) where character_type_id = 1)
        = (select num_slots + 2 from default_character_slots where character_type_id = 1);
    assert login_has_extra_character_slot(sid,1) = 3;
    assert login_claim_reward_item(sid, hero, cid, 'badge') = 1;
    assert login_claim_reward_item(sid, hero, cid, 'badge') = 1;
    assert login_claim_reward_item(sid, house, cid, 'badge') = 0;
    assert login_consume_reward_event(sid, hero, cid, 'first') = 1;
    assert login_consume_reward_event(sid, house, cid, 'first') = 0;
    perform login_update_feature_id_transaction(sid,cid,hero,'bonus',2);
    perform login_update_feature_id_transaction(sid,cid,hero,'bonus',-1);
    assert (select count = 1 from login_get_feature_id_transactions(sid,cid,hero) where item_id='bonus');

    select * into ids from objectidmanager_get_ids(11);
    assert ids.block_end_id - ids.block_start_id + 1 = ids.actual_count;
    insert into objects(object_id,object_name,type_id,scene_id,contained_by,load_with,load_contents,deleted,
                        x,y,z,player_controlled,object_template_id,bank_balance,cash_balance) values
        (hero,'Pilot',1129465167,'tatooine',cell,hero,'Y',0,0,0,0,'Y',-1890265955,180,20),
        (cell,'room',0,'tatooine',house,house,'Y',0,2,3,4,'N',-1388112109,0,0),
        (house,'home',1112885583,'tatooine',0,house,'Y',0,37,20,-7400,'N',12,0,0),
        (bag,'inventory',0,'tatooine',hero,hero,'Y',0,0,0,0,'N',2007924155,0,0),
        (item,'item',0,'tatooine',bag,hero,'Y',0,0,0,0,'N',5,0,0);
    insert into creature_objects(object_id,posture) values (hero,0);
    insert into building_objects(object_id) values (house);
    insert into cell_objects(object_id) values (cell);
    insert into tangible_objects(object_id,owner_id) values (house,hero);
    perform persister_add_player(sid, hero, 'Pilot', 'PILOT');
    assert datalookup_check_character_name('PILOT') = 1;
    assert (select container = house from loader_get_characters(sid));
    select * into verify from loader_verify_character(sid, hero, null);
    assert verify.approved = 'Y' and verify.container_id = house and verify.z = -7400;
    assert (select approved = 'N' from loader_verify_character(sid+1, hero, null));
    -- A cross-scene parent cannot provide coordinates. It still counts
    -- for cycle detection, just like a player-controlled parent.
    update objects set scene_id = 'naboo' where object_id = cell;
    assert (select container_id = hero and x = 0 and containment_check = 3
            from loader_verify_character(sid, hero, null));
    update objects set contained_by = hero where object_id = cell;
    assert (select approved = 'N' from loader_verify_character(sid+1, hero, null));
    assert (select contained_by = cell from objects where object_id = hero);
    assert (select approved = 'Y' and container_id = hero and containment_check = 4
            from loader_verify_character(sid, hero, null));
    assert (select contained_by = 0 and load_with = hero from objects where object_id = hero);
    update objects set contained_by = cell where object_id = hero;
    update objects set scene_id = 'tatooine', player_controlled = 'Y', contained_by = cell where object_id = cell;
    assert (select containment_check = 4 from loader_verify_character(sid, hero, null));
    update objects set contained_by = house, load_with = house, player_controlled = 'N' where object_id = cell;
    update objects set contained_by = cell where object_id = hero;
    update creature_objects set ws_x = 1, ws_y = 2, ws_z = 3 where object_id = hero;
    assert (select x = 1 and y = 2 and z = 3 from loader_verify_character(sid, hero, null));
    assert (select is_found = 1 from loader_locate_structure(house));
    assert (select is_found = 0 from loader_locate_structure(item));
    assert loader_locate_player(hero) = 3;
    assert (select count(*) = 3 from loader_load_object());
    assert (select count(*) = 1 from loader_load_creature_object());
    perform admin_fix_load_with(house,house);
    assert (select load_with = hero from objects where object_id = item);
    assert admin_move_item_to_player(house,hero) = 15;
    assert admin_move_item_to_player(bag,hero) = 6;
    assert admin_move_item_to_player(item,hero) = 1;
    assert persister_subtract_money_from_object(hero,201) = 'N';
    assert persister_subtract_money_from_object(hero,185) = 'Y';
    assert (select bank_balance = 0 and cash_balance = 15 from objects where object_id = hero);

    perform biography_set_biography(hero,'A pilot''s journal.');
    assert (select biography = 'A pilot''s journal.' from biography_get_biography(hero));
    perform objvar_names_add_name(920001,'test.property');
    perform persister_add_object_variable_batch(array[item],'{920001}','{2}','{"a,b"}',1);
    assert (select value = 'a,b' from loader_load_object_variables() where object_id = item);
    perform persister_add_object_variable_batch(array[item,item],'{920001,920001}','{2,2}','{b,c}',2);
    assert (select value = 'c' from loader_load_object_variables() where object_id = item);
    perform persister_update_object_variable_batch(array[item,item],'{920001,920001}','{2,2}','{d,NULL}',2);
    assert (select value is null from loader_load_object_variables() where object_id = item);
    perform persister_remove_object_variable_batch(array[item],'{920001}',1);
    assert not exists (select 1 from loader_load_object_variables() where object_id = item);
    perform persister_update_property_list_batch(array[hero,hero],'{5,5}',1,'{x,y}',2,0);
    perform persister_update_property_list_batch(array[hero],'{5}',0,'{x}',1,0);
    assert (select value = 'y' from loader_load_property_lists() where object_id = hero);
    perform persister_update_property_list_batch(array[hero],'{5}',2,'{NULL}',1,0);
    assert not exists(select 1 from loader_load_property_lists() where object_id = hero);
    perform persister_save_message_batch(array[hero+20],array[item],'{msg}','{"NULL"}','{-1}','{Y}','{1}',1,0);
    assert (select data = 'NULL' and guaranteed = 'Y' from loader_load_messages() where target = item);
    perform persister_acknowledge_message_batch(array[hero+20],1,0);
    assert not exists(select 1 from loader_load_messages() where target = item);
    for i in reverse 3..1 loop
        perform persister_save_location(hero,1,i,0,'place'||i,'tatooine',4,5,6,8);
    end loop;
    perform persister_save_location(hero,1,1,1,null,null,null,null,null,null);
    assert (select name = 'place3' from loader_load_location() where object_id = hero and sequence_number = 2);
    perform persister_save_experience(30,'combat',hero);
    assert (select points = 30 from loader_load_experience() where object_id = hero);
    perform persister_save_waypoint(hero,hero+5,-1,1,2,3,cell,0,'home',25,'Y','N');
    assert (select active = 'Y' from loader_load_waypoint() where object_id = hero);
    perform persister_save_resource_type(array[item],'{ore}','{metal}','{quality 123}','{seed}','{100}',1);
    assert (select resource_name = 'ore' from loader_load_resource_types() where resource_id = item);
    perform persister_save_resource_type(array[item,item],'{stone,steel}','{rock,metal}',
        '{a,b}','{c,d}','{10,-1}',2);
    assert (select resource_name = 'steel' and depleted_timestamp = -1 from resource_types where resource_id = item);
    perform persister_save_bounty_hunter_target(array[hero,hero],array[house,item],2);
    assert (select target_id = item from loader_load_bounty_hunter_targets() where object_id = hero);
    perform persister_save_bounty_hunter_target(array[hero],'{0}',1);

    perform cm_persister_insert_auction_locations(array[house],'{bazaar}',array[hero],'{0.25}',
        array[house],'{0}','{0}','{0}','{0}','{Y}','{10}',1);
    assert (select sales_tax = 0 from auction_locations where location_id = house);
    update auction_locations set sales_tax = -0.5 where location_id = house;
    assert (select sales_tax = -1 from cm_loader_get_location_list() where location_id = house);
    assert (select sales_tax = -0.5 from auction_locations where location_id = house);
    perform cm_persister_update_auction_locations(array[house],'{NULL}','{NULL}','{0.5}',
        '{NULL}','{NULL}','{NULL}','{NULL}','{NULL}','{NULL}','{NULL}',1);
    assert (select location_name = 'bazaar' and sales_tax = 1 from cm_loader_get_location_list() where location_id = house);
    perform cm_persister_insert_market_auctions(array[item],array[hero],array[hero],array[house],'{1}',
        '{100}','{5}','{NULL}','{desc}','{12}','{ring}','{10}','{1}','{1}','{-1}',1);
    perform cm_persister_update_auction_locations(array[house,house],'{shop,NULL}','{NULL,NULL}','{NULL,7.1}',
        '{NULL,NULL}','{NULL,NULL}','{NULL,NULL}','{NULL,NULL}','{NULL,NULL}','{NULL,NULL}','{NULL,NULL}',2);
    assert (select location_name = 'shop' and sales_tax = 7 from auction_locations where location_id = house);
    -- A losing offer raises the current price without changing the
    -- high bidder or the proxy limit. An outbid replaces all three.
    perform cm_persister_insert_market_auction_bids(array[item,item],array[house,house],
        '{1234,1351}','{1500,1500}',2);
    assert (select bidder_id=house and bid=1351 and max_proxy_bid=1500
        from cm_loader_get_bid_list() where item_id=item);
    perform cm_persister_insert_market_auction_bids(array[item],array[hero],'{1700}','{1900}',1);
    perform cm_persister_insert_auction_attributes(array[item,item],'{metal,metal}','{silver,gold}',2);
    assert (select attribute_value = 'silver' from cm_loader_get_auction_attributes() where item_id = item);
    perform cm_persister_update_market_auctions(array[item,item],array[bag,null],'{NULL,0}',2);
    assert (select owner_id = bag and active = 0 from cm_loader_get_auction_list() where item_id = item);
    assert (select bidder_id=hero and bid=1700 and max_proxy_bid=1900
        from cm_loader_get_bid_list() where item_id=item);
    perform cm_persister_delete_auction_locations(array[house],1);
    assert not exists(select 1 from cm_loader_get_bid_list() where item_id = item);
    assert not exists(select 1 from cm_loader_get_auction_attributes() where item_id = item);

    assert persister_rename_character(hero,'Flyer','FLYER') = 1;
    perform login_rename_character(cid,hero,'Flyer');
    assert (select character_name = 'Flyer' from login_get_avatar_list(sid,1));
    assert persister_delete_character(sid+1,hero,0) = 1;
    assert persister_delete_character(sid,hero,0) = 0;
    assert (select approved = 'N' from loader_verify_character(sid,hero,null));
    assert (select result = 1 from admin_restore_character(hero));
    assert (select approved = 'Y' from loader_verify_character(sid,hero,null));
    perform login_delete_character(cid,hero,sid);
    assert not exists(select 1 from login_get_avatar_list(sid,1));
    assert login_restore_character(cid,sid,'Flyer',hero,5,1) = 1;
    assert login_restore_character(cid,sid,'Flyer',hero,5,1) = 1;
    assert (select num_characters = 1 from cluster_list where id = cid);
    perform lazy_deleter_purge_objects_bulk(array[hero,bag,item],3,0);
    assert not exists(select 1 from objects where object_id = hero);
    assert not exists(select 1 from creature_objects where object_id = hero);
end $test$;
rollback;
