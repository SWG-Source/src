-- Deterministic read-only snapshot of a character's persisted state for
-- save/restart/reload and Oracle-vs-PostgreSQL parity diffs.
--
-- Usage:
--   psql -X -qAt -v ON_ERROR_STOP=1 -v character_id=<oid> -d swg -f capture_character_state.sql
--
-- Take one snapshot before graceful shutdown, one after restart, and one after
-- reconnect, then diff the outputs (filtering only expected last_login_time or
-- settled ground coordinates).

\set ON_ERROR_STOP on
\if :{?character_id}
\else
\echo 'Pass -v character_id=<object_id>'
\quit 2
\endif

select 'PLAYER|' || character_object || '|' || coalesce(station_id::text, '')
    || '|' || coalesce(uc_character_name, '')
    || '|' || coalesce(character_full_name, '')
    || '|' || coalesce(to_char(create_time, 'YYYY-MM-DD HH24:MI:SS'), '')
    || '|' || coalesce(to_char(last_login_time, 'YYYY-MM-DD HH24:MI:SS'), '')
from players
where character_object = :character_id;

select 'OBJECT|' || object_id || '|' || coalesce(scene_id, '')
    || '|' || coalesce(x::text, '') || '|' || coalesce(y::text, '') || '|' || coalesce(z::text, '')
    || '|' || coalesce(cash_balance::text, '') || '|' || coalesce(bank_balance::text, '')
    || '|' || coalesce(contained_by::text, '') || '|' || coalesce(load_with::text, '')
    || '|' || coalesce(deleted::text, '')
from objects
where object_id = :character_id;

select 'RELATED|' || o.object_id || '|' || coalesce(o.type_id::text, '')
    || '|' || coalesce(o.contained_by::text, '') || '|' || coalesce(o.load_with::text, '')
    || '|' || coalesce(o.cash_balance::text, '') || '|' || coalesce(o.bank_balance::text, '')
from objects o
where o.contained_by = :character_id or o.load_with = :character_id
order by o.object_id;

select 'PLAYEROBJECT|' || p.object_id || '|' || coalesce(p.station_id::text, '')
from player_objects p
join objects o on o.object_id = p.object_id
where o.contained_by = :character_id or o.load_with = :character_id or p.object_id = :character_id
order by p.object_id;

select 'WAYPOINT|' || w.object_id || '|' || w.waypoint_id
    || '|' || coalesce(w.location_x::text, '') || '|' || coalesce(w.location_y::text, '') || '|' || coalesce(w.location_z::text, '')
    || '|' || coalesce(w.location_scene::text, '') || '|' || coalesce(w.name, '')
    || '|' || coalesce(w.color::text, '') || '|' || coalesce(w.active::text, '')
from waypoints w
where w.object_id = :character_id
   or w.object_id in (select object_id from objects where contained_by = :character_id or load_with = :character_id)
order by w.object_id, w.waypoint_id;

select 'OBJVAR|' || v.object_id || '|' || coalesce(v.name, '')
    || '|' || coalesce(v.type::text, '') || '|' || coalesce(v.value, '')
from object_variables_view v
where v.object_id = :character_id
   or v.object_id in (select object_id from objects where contained_by = :character_id or load_with = :character_id)
-- The VM uses C and Docker may use a language-specific collation.
-- Use the same byte order for e.g. "_notskill" in both snapshots.
order by v.object_id, v.name collate "C", v.type, v.value collate "C";
