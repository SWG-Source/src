-- Initial rows for a new cluster. Never applied over an existing world.

insert into version_number (version_number, min_version_number) values (272, 272);

insert into clock (last_save_time) values (0);

insert into free_object_ids (start_id) values (10000001);

insert into errorlog_level_desc (levelid,descrip) values (0,'DB Error logging disabled.');
insert into errorlog_level_desc (levelid,descrip) values (1,'Basic DB Error logging enabled.');
insert into errorlog_level_desc (levelid,descrip) values (2,'Detailed DB Error logging enabled.');


insert into errorlog_level (levelid) values (2);

insert into character_types values (1,'Normal');
insert into character_types values (2,'Jedi');
insert into character_types values (3,'Spectral');

insert into default_character_slots values (1,5);
insert into default_character_slots values (2,0);
insert into default_character_slots values (3,8);

insert into default_char_limits values (30,10000);

insert into delete_reasons values (0,'NotDeleted','not deleted');
insert into delete_reasons values (1,'Unknown','unknown');
insert into delete_reasons values (2,'Decay','deleted by decay');
insert into delete_reasons values (3,'God','deleted by a god client or console command');
insert into delete_reasons values (4,'Player','deleted by a player action');
insert into delete_reasons values (5,'Script','deleted by a script');
insert into delete_reasons values (6,'CharacterDeleted','deleted because the player deleted the character');
insert into delete_reasons values (7,'ContainerDeleted','deleted because the container was deleted');
insert into delete_reasons values (8,'Publish','deleted by the publish process');
insert into delete_reasons values (9,'BadContainerTransfer','deleted because the object could not be placed in a particular container');
insert into delete_reasons values (10,'Consumed','deleted because the object was used up or consumed by the game');
insert into delete_reasons values (11,'SetupFailed','deleted because an initialization step related to the object failed');
insert into delete_reasons values (12,'Replaced','deleted because the object was replaced by another with newer data');
insert into delete_reasons values (13,'House','deleted house from script');

insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_large.iff',1,0);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_medium.iff',1,0);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_server_a.iff',1,0);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_server_b.iff',2,1);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_server_c.iff',3,2);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_server_d.iff',4,3);
insert into loadbeacon_server_map (object_template,server_id,secondary_server_id)
	values ('object/tangible/loadbeacon/loadbeacon_server_e.iff',5,4);

insert into purge_phases values (0, 'No Purge');
insert into purge_phases values (1, 'Not Warned');
insert into purge_phases values (2, 'Structure Purge Warning Sent');
insert into purge_phases values (3, 'Structure Purge Accomplished');
insert into purge_phases values (4, 'Character Purge Warning Sent');
insert into purge_phases values (5, 'Purged');

-- A new database's accounts are keyed by the gcc32 station id rule
-- (see StationIdFromAccountName.h).
insert into station_id_scheme (id, scheme, basis) values (1, 'gcc32', 'new');
