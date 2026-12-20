-- Lists every station id persisted in the current PostgreSQL schema, one per line:
--   <station id> TAB <account name, if known> TAB <where it is stored>
-- and the label this schema records, if any:
--   label TAB <scheme> TAB <basis>
-- Run with:
--   psql -X -qAt -v ON_ERROR_STOP=1 -d swg -f export_pg.sql > ids.tsv
-- Feed the output to stationIdScheme --postgresql (see README.md).
-- Nothing is changed.

\set ON_ERROR_STOP on
BEGIN;

CREATE TEMP TABLE _swg_station_id_export (
	seq  bigserial primary key,
	line text not null
) ON COMMIT DROP;

DO $swg_export$
DECLARE
	tab          constant text := chr(9);
	objvar_names constant text[] := ARRAY['player_structure.admin_all_characters', 'chronicles.quest_creator_station_id', 'manf.owner_station_id'];
	schema_name  text := current_schema();
	cols         text[][];
	idx          integer;
	t            text;
	c            text;
	is_unsigned  boolean;
	has_col      boolean;
	slot         integer;
	has_view     boolean;
BEGIN
	cols := ARRAY[
		-- login tables
		ARRAY['account_info', 'station_id', 'false'],
		ARRAY['account_reward_events', 'station_id', 'false'],
		ARRAY['account_reward_items', 'station_id', 'false'],
		ARRAY['extra_character_slots', 'station_id', 'false'],
		ARRAY['feature_id_transactions', 'station_id', 'false'],
		ARRAY['purge_accounts', 'station_id', 'false'],
		ARRAY['swg_characters', 'station_id', 'false'],
		ARRAY['account_extract', 'user_id', 'true'],
		-- cluster tables
		ARRAY['players', 'station_id', 'false'],
		ARRAY['player_objects', 'station_id', 'false'],
		ARRAY['accounts', 'station_id', 'false'],
		ARRAY['temp_characters', 'station_id', 'false'],
		ARRAY['account_map', 'parent_id', 'false'],
		ARRAY['account_map', 'child_id', 'false'],
		ARRAY['character_profile', 'station_id', 'false']
	];

	FOR idx IN 1 .. array_length(cols, 1) LOOP
		t := cols[idx][1];
		c := cols[idx][2];
		is_unsigned := cols[idx][3]::boolean;
		SELECT exists (
			SELECT 1 FROM pg_catalog.pg_class cls
			JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
			JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
			WHERE ns.nspname = schema_name AND cls.relname = t
			  AND cls.relkind IN ('r', 'p') AND att.attname = c
			  AND att.attnum > 0 AND NOT att.attisdropped
		) INTO has_col;
		IF NOT has_col THEN
			CONTINUE;
		END IF;
		IF is_unsigned THEN
			EXECUTE format(
				'INSERT INTO pg_temp._swg_station_id_export (line) '
				'SELECT DISTINCT (CASE WHEN %1$I::numeric BETWEEN 2147483648 AND 4294967295 '
				'THEN %1$I::numeric - 4294967296 ELSE %1$I::numeric END)::text || $1 || $1 || $2 '
				'FROM %2$I.%3$I WHERE %1$I IS NOT NULL',
				c, schema_name, t
			) USING tab, t || '.' || c;
		ELSE
			EXECUTE format(
				'INSERT INTO pg_temp._swg_station_id_export (line) '
				'SELECT DISTINCT %1$I::text || $1 || $1 || $2 '
				'FROM %2$I.%3$I WHERE %1$I IS NOT NULL',
				c, schema_name, t
			) USING tab, t || '.' || c;
		END IF;
	END LOOP;

	-- Unpacked int objvars (type 0 is DynamicVariable::INT)
	SELECT exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
		WHERE ns.nspname = schema_name AND cls.relname = 'object_variables'
		  AND cls.relkind IN ('r', 'p') AND att.attname = 'value'
		  AND att.attnum > 0 AND NOT att.attisdropped
	) AND exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
		WHERE ns.nspname = schema_name AND cls.relname = 'object_variable_names'
		  AND cls.relkind IN ('r', 'p') AND att.attname = 'name'
		  AND att.attnum > 0 AND NOT att.attisdropped
	) INTO has_col;
	IF has_col THEN
		EXECUTE format(
			'INSERT INTO pg_temp._swg_station_id_export (line) '
			'SELECT DISTINCT v.value || $1 || $1 || ''object_variables.value ('' || n.name || '')'' '
			'FROM %I.object_variables v JOIN %I.object_variable_names n ON v.name_id = n.id '
			'WHERE n.name = ANY($2) AND v.type = 0 AND coalesce(v.detached, 0) = 0 AND v.value IS NOT NULL',
			schema_name, schema_name
		) USING tab, objvar_names;
	END IF;

	-- Packed objects.objvar_<n>_* slots (type 0 is DynamicVariable::INT)
	slot := 0;
	LOOP
		SELECT exists (
			SELECT 1 FROM pg_catalog.pg_class cls
			JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
			JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
			WHERE ns.nspname = schema_name AND cls.relname = 'objects'
			  AND cls.relkind IN ('r', 'p') AND att.attname = 'objvar_' || slot || '_value'
			  AND att.attnum > 0 AND NOT att.attisdropped
		) INTO has_col;
		EXIT WHEN NOT has_col;
		EXECUTE format(
			'INSERT INTO pg_temp._swg_station_id_export (line) '
			'SELECT DISTINCT %1$I || $1 || $1 || ''objects.'' || $2 || '' ('' || %2$I || '')'' '
			'FROM %3$I.objects WHERE %2$I = ANY($3) AND %4$I = 0 AND %1$I IS NOT NULL',
			'objvar_' || slot || '_value',
			'objvar_' || slot || '_name',
			schema_name,
			'objvar_' || slot || '_type'
		) USING tab, 'objvar_' || slot || '_value', objvar_names;
		slot := slot + 1;
	END LOOP;

	-- Cell allow (3) and ban (4) lists: 'A:<station id>'
	SELECT exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
		WHERE ns.nspname = schema_name AND cls.relname = 'property_lists'
		  AND cls.relkind IN ('r', 'p') AND att.attname = 'value'
		  AND att.attnum > 0 AND NOT att.attisdropped
	) INTO has_col;
	IF has_col THEN
		EXECUTE format(
			'INSERT INTO pg_temp._swg_station_id_export (line) '
			'SELECT DISTINCT substr(value, 3) || $1 || $1 || ''property_lists.value (A:)'' '
			'FROM %I.property_lists WHERE list_id IN (3, 4) AND left(value, 2) = ''A:''',
			schema_name
		) USING tab;
	END IF;

	-- Witnesses: system.accountUsername objvar on characters that entered the world
	SELECT exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
		WHERE ns.nspname = schema_name AND cls.relname = 'players'
		  AND cls.relkind IN ('r', 'p') AND att.attname = 'station_id'
		  AND att.attnum > 0 AND NOT att.attisdropped
	) INTO has_col;
	SELECT exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		WHERE ns.nspname = schema_name AND cls.relname = 'object_variables_view'
		  AND cls.relkind = 'v'
	) INTO has_view;
	IF has_col AND has_view THEN
		EXECUTE format(
			'INSERT INTO pg_temp._swg_station_id_export (line) '
			'SELECT DISTINCT p.station_id::text || $1 || v.value || $1 || ''players.station_id'' '
			'FROM %I.players p JOIN %I.object_variables_view v ON v.object_id = p.character_object '
			'WHERE v.name = ''system.accountUsername'' AND p.station_id IS NOT NULL AND v.value IS NOT NULL',
			schema_name, schema_name
		) USING tab;
	END IF;

	-- Recorded label
	SELECT exists (
		SELECT 1 FROM pg_catalog.pg_class cls
		JOIN pg_catalog.pg_namespace ns ON ns.oid = cls.relnamespace
		JOIN pg_catalog.pg_attribute att ON att.attrelid = cls.oid
		WHERE ns.nspname = schema_name AND cls.relname = 'station_id_scheme'
		  AND cls.relkind IN ('r', 'p') AND att.attname = 'scheme'
		  AND att.attnum > 0 AND NOT att.attisdropped
	) INTO has_col;
	IF has_col THEN
		EXECUTE format(
			'INSERT INTO pg_temp._swg_station_id_export (line) '
			'SELECT ''label'' || $1 || scheme || $1 || basis FROM %I.station_id_scheme',
			schema_name
		) USING tab;
	END IF;
END
$swg_export$;

SELECT line FROM pg_temp._swg_station_id_export ORDER BY seq;
ROLLBACK;
