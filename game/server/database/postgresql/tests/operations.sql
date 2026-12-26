-- Less frequent server calls. Keep the whole fixture in a rolled-back world.
begin;
set local plpgsql.check_asserts = on;
select loader_ensure_list();
do $ops$
declare
    sid integer := -2147483648;
    cid integer;
    hero bigint := 9007199254750001;
    inv bigint := hero+1;
    bank bigint := hero+2;
    pad bigint := hero+3;
    box bigint := hero+4;
    child bigint := hero+5;
    house bigint := hero+6;
    room bigint := hero+7;
    world bigint := hero+8;
    clock_before integer;
    offer_name varchar := 'Gâteau' || chr(983040) || '     42';
begin
    assert (select version_number = 272 and min_version_number <= 272 from loader_get_version_number());
    clock_before := serverclock_get_last_save_time();
    perform persister_set_clock(2147483647);
    assert serverclock_get_last_save_time() = 2147483647;
    perform persister_set_clock(clock_before);
    assert serverclock_get_last_save_time() = clock_before;

    cid := login_register_new_cluster('operations', '127.0.0.1');
    perform login_create_character(cid, sid, 'Senior Pilot', hero, -1, 1);
    assert login_is_cluster_at_limit(cid) = 0 and login_is_account_at_limit(sid) = 0;
    update default_char_limits set cluster_limit = 1, account_limit = 1;
    assert login_is_cluster_at_limit(cid) = 1 and login_is_account_at_limit(sid) = 1;
    assert not exists(select from login_get_open_character_slots(sid,cid));
    assert exists(select from login_get_only_open_character_slots(sid,cid));
    perform login_toggle_disable_character(cid,hero,sid,'N');
    assert login_is_account_at_limit(sid) = 0;
    assert login_enable_disable_character(sid,hero,'Y') = 1;
    assert login_enable_disable_character(sid,world,'N') = 2;
    perform login_set_character_type(cid,sid,hero,2);
    assert (select character_type = 2 from login_get_avatar_list(sid,1));
    assert login_consume_reward_event(sid,hero,cid,repeat('e',255)) = 1;
    assert login_claim_reward_item(sid,hero,cid,repeat('i',255)) = 1;
    assert (select event_id = repeat('e',255) and character_id = hero from login_get_consumed_reward_events(sid));
    assert (select item_id = repeat('i',255) and character_id = hero from login_get_claimed_reward_items(sid));

    insert into objects(object_id, object_template_id, contained_by, load_contents,
                        player_controlled, deleted, bank_balance, name_string_text) values
        (hero,-1,0,'Y','Y',0,0,'hero'),
        (inv,2007924155,hero,'Y','N',0,0,'inventory'),
        (bank,-172438875,hero,'N','N',0,0,'bank'),
        (pad,-1783727815,hero,'Y','N',0,0,'datapad'),
        (box,5,inv,'Y','N',0,0,'box'),
        (child,6,box,'Y','N',0,0,'child'),
        (house,7,0,'Y','N',13,20,'house'),
        (room,8,house,'Y','N',7,0,'room'),
        (world,9,0,'Y','N',0,0,'world');
    insert into building_objects(object_id) values(house);
    insert into tangible_objects(object_id, owner_id, damage_taken) values(house,hero,10),(box,hero,0);
    insert into universe_objects values(world);
    -- A combined balance can exceed int32 even though each half is in
    -- range. Failed and invalid withdrawals must leave both halves intact.
    update objects set bank_balance=2147483647, cash_balance=2147483647 where object_id=world;
    assert persister_subtract_money_from_object(world,2147483647) = 'Y';
    assert (select bank_balance=0 and cash_balance=2147483647 from objects where object_id=world);
    update objects set bank_balance=5,cash_balance=10 where object_id=world;
    assert persister_subtract_money_from_object(world,16) = 'N';
    assert persister_subtract_money_from_object(world,-1) = 'N';
    assert (select bank_balance=5 and cash_balance=10 from objects where object_id=world);
    assert persister_subtract_money_from_object(world,12) = 'Y';
    assert (select bank_balance=0 and cash_balance=3 from objects where object_id=world);
    assert persister_subtract_money_from_object(world,4) = 'N';
    assert (select bank_balance=0 and cash_balance=3 from objects where object_id=world);
    perform loader_locate_universe();
    assert exists(select from loader_load_universe_object() where object_id=world);
    perform persister_add_player(sid,hero,'Senior Pilot',repeat('P',127));
    assert (select character_full_name = 'Senior Pilot' and create_time is not null
            from loader_get_character_name_list() where character_object = hero);
    assert (select uc_character_name = repeat('P',127) from custserv_procs_get_characters_for_account(sid));
    assert (select object_id = house and object_template = 'house' from custserv_procs_get_structures(hero));
    assert exists(select from custserv_procs_get_deleted_items(hero,0) where object_id=house);
    assert not exists(select from custserv_procs_get_deleted_items(hero,1));
    assert admin_restore_house(house) = 1;
    assert admin_restore_house(house) = 2;
    assert (select deleted=0 and bank_balance=1020 from objects where object_id=house);
    assert (select deleted=0 and load_with=house from objects where object_id=room);
    assert (select damage_taken=0 from tangible_objects where object_id=house);
    assert admin_undelete_item(-1) = 2;
    assert admin_player_container(hero,2007924155) = inv;
    perform admin_fix_load_with_depth(hero,hero,-1);
    assert (select id = box from loader_get_contents(inv) id);
    perform admin_move_to_player_bank(box,hero);
    assert (select contained_by=bank and load_with=bank from objects where object_id=box);
    assert (select load_with=bank from objects where object_id=child);
    perform admin_move_to_player_datapad(box,hero,0);
    assert (select contained_by=pad and load_with=hero from objects where object_id=box);
    assert (select load_with=bank from objects where object_id=child);
    perform admin_move_to_player(box,hero);
    assert (select contained_by=inv and load_with=hero from objects where object_id=box);
    assert (select load_with=hero from objects where object_id=child);
    perform admin_move_to_container_depth(box,bank,bank,-1);
    update objects set deleted=7, deleted_date=current_timestamp where object_id in (box,child);
    perform custserv_procs_undelete_item(hero,box,1);
    assert (select deleted=0 and contained_by=inv from objects where object_id=box);
    assert (select deleted=0 and load_with=hero from objects where object_id=child);

    insert into pg_temp.object_list values(box,1);
    perform objvar_names_add_name(930801,'craft.quality');
    assert (select name='craft.quality' from objvar_names_get_name_list() where id=930801);
    perform persister_add_object_variable_batch(array[box],'{930801}','{2}','{test}',1);
    assert (select value='test' from gold_override_load_objvar_overrides('public.') where object_id=box);
    perform persister_save_manf_schem_attribute(1,box,'x',1.25);
    perform persister_save_manf_schem_attribute(1,box,'x',-2.5);
    assert (select value=-2.5 from loader_load_manf_schematic_attributes() where object_id=box);
    perform persister_save_manf_schem_attribute(0,box,'x',null);
    assert not exists(select from loader_load_manf_schematic_attributes() where object_id=box);

    perform cm_persister_insert_auction_locations(array[house,house],'{old,bazaar}',array[hero,hero],
        '{0,2}',array[bank,bank],'{0,0}','{0,0}','{0,0}','{0,0}','{N,Y}','{0,5}',2);
    assert (select location_name='bazaar' and sales_tax=2 from cm_loader_get_location_list() where location_id=house);
    -- The active column also stores the vendor-offer bit (0x4000).
    perform cm_persister_insert_market_auctions(array[box,box],array[hero,hero],array[hero,hero],array[house,house],
        '{1,2}','{100,200}','{5,6}','{NULL,NULL}','{old,new}','{12,12}',array['box',offer_name],
        '{10,10}','{1,16385}','{1,1}','{-1,-1}',2);
    assert (select item_name=offer_name and user_description='new' and buy_now_price=200 and active=16385
        from cm_loader_get_auction_list() where item_id=box);
    -- A vendor refusal clears only the active bit. Retain the offer and
    -- the original owner's item with its quantity until it is collected.
    perform cm_persister_update_market_auctions(array[box],'{NULL}','{16384}',1);
    assert (select active=16384 and creator_id=hero and owner_id=hero and item_name=offer_name
        from cm_loader_get_auction_list() where item_id=box);
    perform cm_persister_insert_market_auction_bids(array[box],array[hero],'{4}','{8}',1);
    perform cm_persister_delete_market_auction_bids(array[box],1);
    assert not exists(select from cm_loader_get_bid_list() where item_id=box);
    assert exists(select from cm_loader_get_auction_list() where item_id=box);
    perform cm_persister_delete_market_auctions(array[box],1);
    assert not exists(select from cm_loader_get_auction_list() where item_id=box);
    assert exists(select from cm_loader_get_location_list() where location_id=house);
end $ops$;
rollback;
