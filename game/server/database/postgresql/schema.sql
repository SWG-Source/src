-- PostgreSQL baseline for the 272 server protocol. NetworkId and
-- BindableInt64 use bigint. Station IDs and CRCs use signed integer.
-- The two locator scratch tables are connection-local, not persisted.

create table errorlog (
    error_id bigint not null,
    timestamp timestamp default current_timestamp not null,
    ora_errno integer not null,
    ora_errmsg varchar(255) not null,
    schema_name varchar(30) not null,
    module_name varchar(80) not null,
    notes varchar(4000),
    constraint pk_errorlog primary key(error_id)
);
create index timestamp_idx on errorlog(timestamp);

create table errorlog_level (
    levelid integer default 0 not null
);

create table errorlog_level_desc (
    levelid integer default 0 not null,
    descrip varchar(50) not null
);

create table errorlog_reraise_limits (
    package varchar(30) not null,
    procedure varchar(30) not null,
    errorlimit integer default 0 not null,
    errorcount integer default 0 not null,
    unlimited_flag integer default 0 not null,
    constraint pk_reraise_limits primary key(package, procedure)
);

create table errorlog_values (
    error_id bigint not null,
    element_owner varchar(30) not null,
    element_name varchar(30) not null,
    element_type varchar(30) not null,
    element_value varchar(4000) null,
    constraint fk_errorlog foreign key(error_id) references errorlog(error_id)
);
create index fk_errorlog_values_idx on errorlog_values(error_id);

create table version_number (
    version_number integer,
    min_version_number integer,
    golddata varchar(100),
    branch_name varchar(30),
    primary key (version_number)
);

create table account_map (
    parent_id integer not null,
    child_id integer not null,
    constraint account_map_uk1 unique (child_id, parent_id),
    constraint account_map_uk2 unique (child_id)
);

create table accounts (
    station_id integer,
    num_lots integer,
    is_outcast char(1),
    cheater_level double precision,
    max_lots_adjustment integer,
    house_id bigint,
    constraint pk_accounts primary key (station_id)
);

create table armor (
    object_id bigint,
    layer integer,
    effectiveness integer,
    integrity integer,
    special_protections varchar(1000),
    encumberance_0 integer,
    encumberance_1 integer,
    encumberance_2 integer,
    encumberance_3 integer,
    encumberance_4 integer,
    encumberance_5 integer,
    encumberance_6 integer,
    encumberance_7 integer,
    encumberance_8 integer,
    object_template varchar(255),
    constraint pk_armor primary key (object_id, layer)
);

create table auction_locations (
    location_id bigint,
    owner_id bigint,
    location_name varchar(256),
    sales_tax double precision default 0,
    sales_tax_bank_id bigint default 0,
    empty_date bigint not null,
    last_access_date bigint not null,
    inactive_date bigint not null,
    status bigint default 0 not null,
    search_enabled char(1) default 'Y',
    entrance_charge integer default 0 not null,
    constraint pk_auction_locations primary key (location_id)
);
create index auction_location_name_idx on auction_locations (location_name);

create table automated_queries (
    id integer not null,
    starttime timestamp,
    endtime timestamp,
    createtime timestamp default current_timestamp not null,
    status varchar(30) default 'ready' not null,
    type varchar(30) not null,
    run_serial integer default 0 not null,
    exec_order integer default 0,
    query_text varchar(4000) not null
);

create table battlefield_marker_objects (
    object_id bigint,
    region_name varchar(500),
    primary key (object_id)
);
create index region_name_idx on battlefield_marker_objects (region_name);

create table battlefield_participants (
    region_object_id bigint,
    character_object_id bigint,
    faction_id integer,
    constraint pk_battlefield_participants primary key (region_object_id, character_object_id)
);

create table biographies (
    object_id bigint,
    biography varchar(1024),
    constraint pk_biographies primary key (object_id)
);

create table bounty_hunter_targets (
    object_id bigint not null,
    target_id bigint not null,
    constraint pk_bounty_hunter_targets primary key (object_id)
);

create table building_objects (
    object_id bigint,
    maintenance_cost integer,
    time_last_checked double precision,
    is_public char(1),
    city_id integer,
    primary key (object_id)
);

create table cell_objects (
    object_id bigint,
    cell_number integer,
    is_public char(1),
    primary key (object_id)
);

create table city_objects (
    object_id bigint,
    primary key (object_id)
);

create table clock (
    last_save_time integer,
    last_save_timestamp timestamp,
    constraint pk_clock primary key (last_save_time)
);

create table creature_objects (
    object_id bigint,
    scale_factor double precision,
    states bigint,
    posture integer,
    shock_wounds integer,
    master_id bigint,
    rank integer,
    base_walk_speed double precision,
    base_run_speed double precision,
    attribute_0 integer,
    attribute_1 integer,
    attribute_2 integer,
    attribute_3 integer,
    attribute_4 integer,
    attribute_5 integer,
    attribute_6 integer,
    attribute_7 integer,
    attribute_8 integer,
    attribute_9 integer,
    attribute_10 integer,
    attribute_11 integer,
    attribute_12 integer,
    attribute_13 integer,
    attribute_14 integer,
    attribute_15 integer,
    attribute_16 integer,
    attribute_17 integer,
    attribute_18 integer,
    attribute_19 integer,
    attribute_20 integer,
    attribute_21 integer,
    attribute_22 integer,
    attribute_23 integer,
    attribute_24 integer,
    attribute_25 integer,
    attribute_26 integer,
    persisted_buffs varchar(1000),
    ws_x double precision,
    ws_y double precision,
    ws_z double precision,
    primary key (object_id)
);

create table delete_reasons (
    reason_code integer,
    tag varchar(100),
    description varchar(1000),
    constraint pk_delete_reasons primary key (reason_code)
);

create table experience_points (
    object_id bigint,
    experience_type varchar(500),
    points integer,
    constraint pk_experience_points primary key (object_id, experience_type)
);

create table factory_objects (
    object_id bigint,
    constraint pk_factory_objects primary key (object_id)
);

create table free_object_ids (
    start_id bigint,
    end_id bigint,
    constraint pk_free_object_ids primary key (start_id)
);

create table gcw_leaderboard (
    period integer,
    period_end integer,
    last_updated integer,
    constraint gcw_leaderboard_period_key primary key (period),
    constraint gcw_leaderboard_period_end_uq unique (period_end)
);
create table gcw_leaderboard_entries (
    entry integer,
    period integer,
    type integer,
    faction integer,
    entity bigint,
    score double precision,
    constraint gcw_leaderboard_entry_key primary key (entry)
);
create index gcw_leaderboard_period_idx on gcw_leaderboard (period, period_end, last_updated);
create index gcw_leaderboard_entry_idx on gcw_leaderboard_entries (period, type, faction, entity, score);
create sequence gcw_leaderboard_period_seq start with 1 increment by 1;
create sequence gcw_leaderboard_entry_seq start with 1 increment by 1;

create table guild_objects (
    object_id bigint,
    primary key (object_id)
);

create table harvester_installation_objects (
    object_id bigint,
    installed_efficiency double precision,
    max_extraction_rate integer,
    current_extraction_rate double precision,
    max_hopper_amount integer,
    hopper_resource bigint,
    hopper_amount double precision,
    resource_type bigint,
    constraint pk_harvester_inst_objects primary key (object_id)
);

create table installation_objects (
    object_id bigint,
    installation_type integer,
    activated char(1),
    tick_count double precision,
    activate_start_time double precision,
    power double precision,
    power_rate double precision,
    primary key (object_id)
);

create table intangible_objects (
    object_id bigint,
    count integer,
    constraint pk_intangible_objects primary key (object_id)
);

create table loadbeacon_server_map (
    object_template varchar(255),
    server_id integer,
    secondary_server_id integer,
    constraint pk_loadbeacon_server_map primary key (object_template)
);

create table location_lists (
    object_id bigint,
    list_id integer,
    sequence_number integer,
    name varchar(255),
    scene varchar(50),
    x double precision,
    y double precision,
    z double precision,
    radius double precision,
    constraint pk_location_lists primary key (object_id, list_id, sequence_number)
);

create table manf_schematic_attributes (
    object_id bigint,
    attribute_type varchar(500),
    value double precision,
    constraint pk_manf_schematic_attributes primary key (object_id, attribute_type)
);

create table manf_schematic_objects (
    object_id bigint,
    creator_id bigint,
    creator_name varchar(127),
    items_per_container integer,
    manufacture_time double precision,
    draft_schematic integer,
    constraint pk_manf_schematic_objects primary key (object_id)
);

create table manufacture_inst_objects (
    object_id bigint,
    constraint pk_manufacture_inst_objects primary key (object_id)
);

create table market_auction_attributes (
    item_id bigint,
    attribute_name varchar(1000),
    attribute_value varchar(1000),
    constraint pk_market_auction_attributes primary key (item_id, attribute_name)
);

create table market_auction_bids (
    item_id bigint,
    bidder_id bigint,
    bid integer,
    max_proxy_bid integer,
    constraint pk_market_auction_bids primary key (item_id)
);

create table market_auctions (
    item_id bigint,
    location_id bigint,
    creator_id bigint,
    owner_id bigint,
    min_bid integer,
    buy_now_price integer,
    auction_timer integer,
    user_description varchar(4000),
    item_name varchar(4000),
    oob varchar(4000),
    category integer,
    item_timer integer,
    active integer,
    item_size bigint default 1 not null,
    object_template_id integer,
    constraint pk_market_auctions primary key (item_id)
);
create index market_auction_location_idx on market_auctions (location_id);

create table messages (
    message_id bigint,
    target bigint,
    method varchar(50),
    data varchar(4000),
    call_time integer,
    guaranteed char(1),
    delivery_type integer,
    primary key (message_id)
);
create index object_idx on messages (target);

create table mission_objects (
    object_id bigint,
    difficulty integer,
    end_x double precision,
    end_y double precision,
    end_z double precision,
    end_cell bigint,
    end_scene integer,
    mission_creator varchar(127),
    reward integer,
    root_script_name varchar(100),
    start_x double precision,
    start_y double precision,
    start_z double precision,
    start_cell bigint,
    start_scene integer,
    description_table varchar(100),
    description_text varchar(100),
    title_table varchar(100),
    title_text varchar(100),
    mission_holder_id bigint,
    status integer,
    mission_type integer,
    target_appearance integer,
    target_name varchar(127),
    constraint pk_mission_objects primary key (object_id)
);

create table object_templates (
    id integer,
    name varchar(255),
    constraint pk_object_templates primary key (id)
);
create index object_templates_name_idx on object_templates (name);

create table object_variable_names (
    id integer,
    name varchar(500),
    constraint pk_object_variable_names primary key (id)
);
create index object_variable_name_index on object_variable_names(name);

create table object_variables (
    object_id bigint,
    name_id integer,
    type integer,
    value varchar(1000),
    detached integer,
    constraint pk_object_variables primary key (object_id,name_id)
);

create table objects (
    object_id bigint,
    x double precision,
    y double precision,
    z double precision,
    quaternion_w double precision,
    quaternion_x double precision,
    quaternion_y double precision,
    quaternion_z double precision,
    node_x integer,
    node_y integer,
    node_z integer,
    type_id integer,
    scene_id varchar(50),
    controller_type integer,
    deleted integer,
    object_name varchar(127),
    volume integer,
    contained_by bigint,
    slot_arrangement integer,
    player_controlled char(1),
    cache_version integer,
    load_contents char(1),
    cash_balance integer,
    bank_balance integer,
    complexity double precision,
    name_string_table varchar(500),
    name_string_text varchar(500),
    object_template_id integer,
    static_item_name varchar(128),
    static_item_version integer,
    conversion_id integer,
    deleted_date timestamp,
    load_with bigint,
    objvar_0_name varchar(50),
    objvar_0_type integer,
    objvar_0_value varchar(50),
    objvar_1_name varchar(50),
    objvar_1_type integer,
    objvar_1_value varchar(50),
    objvar_2_name varchar(50),
    objvar_2_type integer,
    objvar_2_value varchar(50),
    objvar_3_name varchar(50),
    objvar_3_type integer,
    objvar_3_value varchar(50),
    objvar_4_name varchar(50),
    objvar_4_type integer,
    objvar_4_value varchar(50),
    objvar_5_name varchar(50),
    objvar_5_type integer,
    objvar_5_value varchar(50),
    objvar_6_name varchar(50),
    objvar_6_type integer,
    objvar_6_value varchar(50),
    objvar_7_name varchar(50),
    objvar_7_type integer,
    objvar_7_value varchar(50),
    objvar_8_name varchar(50),
    objvar_8_type integer,
    objvar_8_value varchar(50),
    objvar_9_name varchar(50),
    objvar_9_type integer,
    objvar_9_value varchar(50),
    objvar_10_name varchar(50),
    objvar_10_type integer,
    objvar_10_value varchar(50),
    objvar_11_name varchar(50),
    objvar_11_type integer,
    objvar_11_value varchar(50),
    objvar_12_name varchar(50),
    objvar_12_type integer,
    objvar_12_value varchar(50),
    objvar_13_name varchar(50),
    objvar_13_type integer,
    objvar_13_value varchar(50),
    objvar_14_name varchar(50),
    objvar_14_type integer,
    objvar_14_value varchar(50),
    objvar_15_name varchar(50),
    objvar_15_type integer,
    objvar_15_value varchar(50),
    objvar_16_name varchar(50),
    objvar_16_type integer,
    objvar_16_value varchar(50),
    objvar_17_name varchar(50),
    objvar_17_type integer,
    objvar_17_value varchar(50),
    objvar_18_name varchar(50),
    objvar_18_type integer,
    objvar_18_value varchar(50),
    objvar_19_name varchar(50),
    objvar_19_type integer,
    objvar_19_value varchar(50),
    script_list varchar(2000),
    constraint pk_objects primary key (object_id)
);
create index chunk_idx on objects (node_x, node_z, scene_id, deleted, contained_by, player_controlled, load_contents);
create index deleted_object_idx on objects (deleted_date);
create index load_with_idx on objects (load_with);
create index container_idx on objects (contained_by);

create table planet_objects (
    object_id bigint,
    planet_name varchar(100),
    primary key (object_id)
);

create table player_objects (
    object_id bigint,
    station_id integer,
    personal_profile_id varchar(200),
    character_profile_id varchar(200),
    skill_title varchar(200),
    born_date integer,
    played_time integer,
    force_regen_rate double precision,
    force_power integer,
    max_force_power integer,
    num_lots integer,
    active_quests varchar(512),
    completed_quests varchar(512),
    current_quest integer,
    quests varchar(4000),
    role_icon_choice integer,
    quests2 varchar(4000),
    quests3 varchar(4000),
    quests4 varchar(4000),
    skill_template varchar(200),
    working_skill varchar(200),
    current_gcw_points integer,
    current_gcw_rating integer,
    current_pvp_kills integer,
    lifetime_gcw_points bigint,
    max_gcw_imperial_rating integer,
    max_gcw_rebel_rating integer,
    lifetime_pvp_kills integer,
    next_gcw_rating_calc_time integer,
    collections varchar(4000),
    show_backpack char(1),
    show_helmet char(1),
    collections2 varchar(4000),
    constraint pk_player_objects primary key (object_id)
);

create table player_quest_objects (
    object_id bigint,
    title varchar(256),
    description varchar(4000),
    creator bigint,
    total_tasks integer,
    difficulty integer,
    task_title1 varchar(128),
    task_description1 varchar(4000),
    task_title2 varchar(128),
    task_description2 varchar(4000),
    task_title3 varchar(128),
    task_description3 varchar(4000),
    task_title4 varchar(128),
    task_description4 varchar(4000),
    task_title5 varchar(128),
    task_description5 varchar(4000),
    task_title6 varchar(128),
    task_description6 varchar(4000),
    task_title7 varchar(128),
    task_description7 varchar(4000),
    task_title8 varchar(128),
    task_description8 varchar(4000),
    task_title9 varchar(128),
    task_description9 varchar(4000),
    task_title10 varchar(128),
    task_description10 varchar(4000),
    task_title11 varchar(128),
    task_description11 varchar(4000),
    task_title12 varchar(128),
    task_description12 varchar(4000),
    constraint pk_player_quest_objects primary key (object_id)
);

create table players (
    character_object bigint,
    station_id integer,
    uc_character_name varchar(127),
    character_full_name varchar(127),
    create_time timestamp,
    last_login_time timestamp default current_timestamp,
    constraint pk_players primary key (character_object)
);
create index players_station_id_idx on players (station_id);

create table property_lists (
    object_id bigint,
    list_id integer,
    value varchar(500),
    constraint pk_property_lists primary key (object_id, list_id, value)
);

create table publish_player_fixup (
    player_object_id bigint,
    x double precision,
    y double precision,
    z double precision,
    constraint pk_publish_player_fixup primary key (player_object_id)
);

create table resource_container_objects (
    object_id bigint,
    resource_type bigint,
    quantity integer,
    source bigint,
    primary key (object_id)
);

create table resource_types (
    resource_id bigint,
    resource_name varchar(100),
    resource_class varchar(100),
    attributes varchar(1024),
    fractal_seeds varchar(1024),
    depleted_timestamp integer,
    constraint pk_resource_types primary key (resource_id)
);

create table scripts (
    object_id bigint,
    sequence_no integer,
    script varchar(100),
    detached integer,
    primary key (object_id, sequence_no)
);

create table scruncher (
    new_object_id bigint,
    old_object_id bigint,
    constraint pk_scruncher primary key (old_object_id)
);

create table ship_objects (
    object_id bigint,
    slide_dampener double precision,
    current_chassis_hit_points double precision,
    maximum_chassis_hit_points double precision,
    chassis_type integer,
    cmp_armor_hp_maximum varchar(400),
    cmp_armor_hp_current varchar(400),
    cmp_efficiency_general varchar(400),
    cmp_efficiency_eng varchar(400),
    cmp_eng_maintenance varchar(400),
    cmp_mass varchar(400),
    cmp_crc varchar(500),
    cmp_hp_current varchar(400),
    cmp_hp_maximum varchar(400),
    cmp_flags varchar(400),
    cmp_names varchar(4000),
    weapon_damage_maximum varchar(400),
    weapon_damage_minimum varchar(400),
    weapon_effectiveness_shields varchar(400),
    weapon_effectiveness_armor varchar(400),
    weapon_eng_per_shot varchar(400),
    weapon_refire_rate varchar(400),
    weapon_ammo_current varchar(400),
    weapon_ammo_maximum varchar(400),
    weapon_ammo_type varchar(400),
    shield_hp_front_maximum double precision,
    shield_hp_back_maximum double precision,
    shield_recharge_rate double precision,
    capacitor_eng_maximum double precision,
    capacitor_eng_recharge_rate double precision,
    engine_acc_rate double precision,
    engine_deceleration_rate double precision,
    engine_pitch_acc_rate double precision,
    engine_yaw_acc_rate double precision,
    engine_roll_acc_rate double precision,
    engine_pitch_rate_maximum double precision,
    engine_yaw_rate_maximum double precision,
    engine_roll_rate_maximum double precision,
    engine_speed_maximum double precision,
    reactor_eng_generation_rate double precision,
    booster_eng_maximum double precision,
    booster_eng_recharge_rate double precision,
    booster_eng_consumption_rate double precision,
    booster_acc double precision,
    booster_speed_maximum double precision,
    droid_if_cmd_speed double precision,
    installed_dcd bigint,
    chassis_cmp_mass_maximum double precision,
    cmp_creators varchar(400),
    cargo_hold_contents_maximum integer,
    cargo_hold_contents_current integer,
    cargo_hold_contents varchar(500),
    constraint pk_ship_objects primary key (object_id)
);

create table static_objects (
    object_id bigint,
    primary key (object_id)
);

create table tangible_objects (
    object_id bigint,
    max_hit_points integer,
    owner_id bigint,
    visible char(1),
    appearance_data varchar(2000),
    interest_radius integer,
    pvp_type integer,
    pvp_faction integer,
    damage_taken integer,
    custom_appearance varchar(2000),
    count integer,
    condition integer,
    creator_id bigint,
    source_draft_schematic integer,
    constraint pk_tangible_objects primary key (object_id)
);
create index owner_id_idx on tangible_objects(owner_id);

create table temp_characters (
    transaction_type integer,
    station_id integer,
    cluster_name varchar(120),
    character_name varchar(30),
    object_id bigint,
    template_name varchar(120)
);

create table token_objects (
    object_id bigint,
    reference bigint,
    target_server_template_name varchar(500),
    target_shared_template_name varchar(500),
    waypoint bigint,
    primary key (object_id)
);

create table universe_objects (
    object_id bigint,
    primary key (object_id)
);

create table vehicle_objects (
    object_id bigint,
    bogus integer,
    primary key (object_id)
);

create table waypoints (
    object_id bigint,
    waypoint_id bigint,
    appearance_name_crc integer,
    location_x double precision,
    location_y double precision,
    location_z double precision,
    location_cell bigint,
    location_scene integer,
    name varchar(512),
    color integer,
    active char(1),
    constraint pk_waypoints primary key (waypoint_id)
);
create index waypoint_load_idx on waypoints (object_id);

create table weapon_objects (
    object_id bigint,
    min_damage integer,
    max_damage integer,
    damage_type integer,
    elemental_type integer,
    elemental_value integer,
    attack_speed double precision,
    wound_chance double precision,
    accuracy integer,
    attack_cost integer,
    damage_radius double precision,
    min_range double precision,
    max_range double precision,
    constraint pk_weapon_objects primary key (object_id)
);

create table account_extract (
    user_id bigint,
    subscription_id integer,
    plan_id integer,
    plan_desc varchar(255),
    status integer,
    status_desc varchar(60),
    close_date timestamp,
    total_entitled_time integer,
    constraint account_extract_pk primary key (user_id)
);

create table account_info (
    station_id integer not null,
    completed_tutorial char(1),
    constraint account_info_pk primary key (station_id)
);

create table account_reward_events (
    station_id integer,
    event_id varchar(255),
    date_consumed timestamp,
    cluster_id integer,
    character_id bigint,
    constraint pk_account_reward_events primary key (station_id, event_id)
);

create table account_reward_items (
    station_id integer,
    item_id varchar(255),
    date_claimed timestamp,
    cluster_id integer,
    character_id bigint,
    constraint pk_account_reward_items primary key (station_id, item_id)
);

create table character_types (
    id integer not null,
    description varchar(1000) not null,
    constraint pk_character_types primary key (id)
);

create table cluster_list (
    id integer,
    name varchar(255),
    num_characters integer,
    address varchar(255),
    port integer default 44463,
    secret char(1),
    locked char(1),
    not_recommended char(1),
    group_id integer default 1 not null,
    online_player_limit integer default 100,
    online_free_trial_limit integer,
    free_trial_can_create_char char(1),
    online_tutorial_limit integer default 350,
    constraint pk_cluster_list primary key (id)
);

create table default_char_limits (
    account_limit integer not null,
    cluster_limit integer not null
);

create table default_character_slots (
    character_type_id integer not null,
    num_slots integer not null,
    constraint pk_default_character_slots primary key (character_type_id)
);

create table extra_character_slots (
    station_id integer not null,
    cluster_id integer not null,
    character_type_id integer not null,
    num_extra_slots integer not null,
    constraint pk_extra_character_slots primary key (station_id,cluster_id,character_type_id)
);

create table feature_id_transactions (
    station_id integer,
    cluster_id integer,
    character_id bigint,
    item_id varchar(255),
    date_updated timestamp,
    count integer,
    constraint pk_feature_id_transactions primary key (station_id, cluster_id, character_id, item_id)
);

create table purge_accounts (
    station_id integer,
    purge_phase integer,
    purge_start_date timestamp,
    purge_phase_date timestamp,
    purge_lock timestamp,
    constraint purge_accounts_pk primary key (station_id)
);

create table purge_phases (
    id integer,
    description varchar(200),
    constraint purge_phases_pk primary key (id)
);

create table station_id_scheme (
    id integer default 1 not null,
    scheme varchar(16) not null,
    basis varchar(16) not null,
    recorded_at timestamp default current_timestamp not null,
    constraint station_id_scheme_pk primary key (id),
    constraint station_id_scheme_one_row check (id = 1),
    constraint station_id_scheme_scheme check (scheme in ('gcc32', 'gcc64')),
    constraint station_id_scheme_basis check (basis in ('new', 'evidence', 'asserted'))
);

create table statuses (
    id integer,
    description varchar(200),
    do_purge char(1),
    reviewed char(1),
    constraint statuses_pk primary key (id)
);

create table swg_characters (
    station_id integer not null,
    cluster_id integer not null,
    character_name varchar(127) not null,
    object_id bigint,
    character_type integer,
    template_id integer,
    enabled char(1) default 'Y' not null
);
alter table swg_characters
add constraint pk_swg_character primary key (station_id, cluster_id, character_name);

create table character_profile (
    cluster_name varchar(50) not null,
    character_id bigint not null,
    character_name varchar(127),
    object_name varchar(127),
    x double precision,
    y double precision,
    z double precision,
    scene_id varchar(50),
    cash_balance double precision,
    bank_balance double precision,
    object_template_name varchar(500),
    station_id integer,
    contained_by bigint,
    create_time timestamp,
    played_time timestamp,
    num_lots bigint,
    constraint pk_character_profile primary key (cluster_name, character_id)
);

alter table market_auctions add constraint market_auctions_location_id_fk
  foreign key(location_id) references auction_locations(location_id) on delete cascade;
alter table market_auction_bids add constraint market_auction_bids_item_id_fk
  foreign key(item_id) references market_auctions on delete cascade;
alter table market_auction_attributes add constraint market_attributes_item_id_fk
  foreign key(item_id) references market_auctions on delete cascade;

create sequence next_object_variable_name;
create sequence seq_errorlog;
create sequence seq_queries;
create unique index one_unbounded_range on free_object_ids ((true)) where end_id is null;
create index swg_characters_cluster_object on swg_characters (cluster_id, object_id);
create index players_name on players (uc_character_name);
