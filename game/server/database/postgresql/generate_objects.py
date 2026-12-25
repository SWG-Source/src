#!/usr/bin/env python3
"""Generate PostgreSQL snapshot routines from the same signatures as make_queries.pl.

The C++ bind order is positional. Keep it in one place, including types whose
persistence consists solely of an object_id. Run from manage.sh, before psql.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent
ACCOUNT = {'house_id', 'account_is_outcast', 'account_cheater_level',
           'account_max_lots_adjustment'}
DEFAULTS = {
    'static_item_version': 0, 'conversion_id': 0,
    'current_gcw_points': 0, 'current_gcw_rating': -1, 'current_pvp_kills': 0,
    'lifetime_gcw_points': 0, 'max_gcw_imperial_rating': -1,
    'max_gcw_rebel_rating': -1, 'lifetime_pvp_kills': 0,
    'next_gcw_rating_calc_time': 0, 'show_backpack': "'Y'", 'show_helmet': "'Y'"
}


def definitions():
    ddl = (ROOT / 'schema.sql').read_text()
    tables = {}
    for name, body in re.findall(r'create table (\w+) \(\n(.*?)\n\);', ddl, re.S):
        tables[name] = dict(re.findall(
            r'^    (\w+) (bigint|integer|double precision|varchar|char)\b', body, re.M))
    spec = (ROOT.parent / 'packages' / 'persister.plsqlh').read_text().lower()
    calls = {}
    for op, name, body in re.findall(
            r'\bprocedure\s+(save|add|remove)_(object|\w+_obj)\s*\((.*?)\)\s*;', spec, re.S):
        fields = [re.fullmatch(r'\s*p_(\w+)\s+\w+\s*', arg).group(1)
                  for arg in body.split(',')]
        if fields.pop() != 'chunk_size':
            raise ValueError('Missing chunk_size for ' + name)
        calls[op, name] = fields
    if len(calls) != 3 * 25:
        raise ValueError('Expected save/add/remove for all 25 object types')
    for op, name in sorted(calls):
        if op != 'save':
            continue
        fields = calls[op, name]
        if calls['add', name] != fields or calls['remove', name] != ['object_id']:
            raise ValueError('Inconsistent object signatures for ' + name)
        load = name + ('ect' if name.endswith('_obj') else '')
        table = load.replace('harvester_inst_', 'harvester_installation_') + 's'
        types = {}
        for field in fields:
            src = 'accounts' if field in ACCOUNT else table
            types[field] = tables[src][column(field)]
        yield name, load, table, fields, types


def column(field):
    return field[8:] if field.startswith('account_') else field


def loader(load, table, fields, types):
    # The base object's key is the *last* array on writes, first on reads.
    columns = ['object_id'] + [f for f in fields if f != 'object_id']
    result = [f + ' ' + types[f] for f in columns]
    values = []
    for f in columns:
        value = ('a.' if f in ACCOUNT else 't.') + column(f)
        if f in DEFAULTS:
            value = 'coalesce({}, {})'.format(value, DEFAULTS[f])
        values.append(value)
    join = ''
    if table == 'player_objects':
        join = ' join accounts a on a.station_id = t.station_id'
    if table == 'objects':
        result.append('container_level integer')
        values.append('l.container_level')
    print('create or replace function loader_load_{}()'.format(load))
    print('returns table ({}) language sql stable as $$'.format(', '.join(result)))
    print('    select', ', '.join(values))
    print('    from pg_temp.object_list l join', table, 't using (object_id)' + join)
    print('$$;\n')


def accounts(add):
    # Several players can share an account. Apply their updates in batch
    # order, even when the player delta omits an unchanged station_id.
    if add:
        print("""
    insert into accounts(station_id, house_id, is_outcast, cheater_level, max_lots_adjustment)
        select * from unnest(p_station_id, p_house_id, p_account_is_outcast,
                              p_account_cheater_level, p_account_max_lots_adjustment) a(station_id,house_id,outcast,level,lots)
        where a.station_id is not null
        on conflict (station_id) do nothing;""")
    else:
        print("""
    for i in 1..p_chunk_size loop
        if p_station_id[i] is not null then
            insert into accounts(station_id, is_outcast, cheater_level)
            values (p_station_id[i], '0', 0) on conflict (station_id) do nothing;
        end if;
        update accounts set
            house_id = coalesce(p_house_id[i], house_id),
            is_outcast = coalesce(p_account_is_outcast[i], is_outcast),
            cheater_level = coalesce(p_account_cheater_level[i], cheater_level),
            max_lots_adjustment = coalesce(p_account_max_lots_adjustment[i], max_lots_adjustment)
        where station_id = (select station_id from player_objects where object_id = p_object_id[i]);
    end loop;""")


def writer(name, table, fields, types, op):
    if op == 'remove':
        fields = ['object_id']
    params = ['p_{} {}[]'.format(f, types[f]) for f in fields]
    print('create or replace function persister_{}_{}({}, p_chunk_size integer)'.format(
        op, name, ', '.join(params)))
    print('returns void language plpgsql as $$')
    if op == 'save' and table == 'objects':
        print('declare i integer;')
    print('begin')
    print('    perform swg_check_batch(p_chunk_size, {});'.format(
        ', '.join('cardinality(p_{})'.format(f) for f in fields)))
    if op == 'remove':
        print('    delete from', table, 'where object_id = any(p_object_id);')
        print('end $$;\n')
        return
    add = op == 'add'
    # Repeated deltas can each set different columns of the same row.
    # Single-element slices reuse the same writer without re-entering this
    # branch. The base writer, like Oracle, processes deletes ahead of saves.
    if add or len(fields) > 1:
        print('    if p_chunk_size > 1 and swg_repeated_ids(p_object_id) then')
        if table == 'objects' and not add:
            print('        for i in select j from generate_series(1, p_chunk_size) j')
            print('            order by (coalesce(p_deleted[j], 0) <> 0) desc, j loop')
        else:
            print('        for i in 1..p_chunk_size loop')
        print('            perform persister_{}_{}({}, 1);'.format(
            op, name, ', '.join('p_{}[i:i]'.format(f) for f in fields)))
        print('        end loop;')
        print('        return;')
        print('    end if;')
    local = [f for f in fields if f not in ACCOUNT]
    columns = [column(f) for f in local]
    source = 'unnest({}) v({})'.format(', '.join('p_' + f for f in local), ', '.join(columns))
    assignments = []
    for col in columns:
        if col == 'object_id':
            continue
        if table == 'objects' and col == 'cache_version' and not add:
            assignments.append("""cache_version = case
            when coalesce(v.x, v.y, v.z, v.quaternion_w, v.quaternion_x,
                          v.quaternion_y, v.quaternion_z) is not null
                 or v.contained_by is not null or v.cache_version is not null
            then 0 else t.cache_version end""")
        else:
            assignments.append('{0} = coalesce({1}.{0}, t.{0})'.format(
                col, 'excluded' if add else 'v'))
    if add:
        values = ['0' if c == 'cache_version' else 'v.' + c for c in columns]
        print('    insert into', table, 'as t (' + ', '.join(columns) + ')')
        print('    select', ', '.join(values), 'from', source)
        print('    on conflict (object_id) do', 'update set\n        ' +
              ',\n        '.join(assignments) + ';' if assignments else 'nothing;')
    elif assignments:
        condition = 't.object_id = v.object_id'
        if table == 'objects':
            print("""    update objects t set deleted = v.deleted, deleted_date = current_timestamp, load_with = null
    from unnest(p_object_id, p_deleted) v(object_id, deleted)
    where t.object_id = v.object_id and v.deleted <> 0;""")
            condition += ' and coalesce(v.deleted, 0) = 0'
        print('    update', table, 't set\n        ' + ',\n        '.join(assignments))
        print('    from', source, '\n    where', condition + ';')
    if table == 'player_objects':
        accounts(add)
    print('end $$;\n')


def upgrade_text():
    # Only touch fields of the installed SWG schema. No operator-added tables
    # or columns. Scan each table at most once, and only on the first upgrade.
    print(r'\if :legacy_text')
    ddl = (ROOT / 'schema.sql').read_text()
    for table, body in re.findall(r'create table (\w+) \(\n(.*?)\n\);', ddl, re.S):
        edits, tests = [], []
        for col in re.findall(r'^    (\w+) varchar\b', body, re.M):
            value = 'swg_escape_text({})'.format(col)
            if (table, col) == ('market_auctions', 'item_name'):
                tests.append('strpos(item_name, chr(9)) > 0')
                value = 'replace({}, chr(9), chr(983040))'.format(value)
            edits.append('{} = {}'.format(col, value))
            tests.append(r"""{} collate "C" ~ U&'[\+0F0000-\+0F00FF]'""".format(col))
        if edits:
            print('update public.{} set {} where {};'.format(table, ', '.join(edits), ' or '.join(tests)))
    print(r'\endif')


def main():
    if '--with-upgrade' in sys.argv:
        upgrade_text()
    for name, load, table, fields, types in definitions():
        loader(load, table, fields, types)
        for op in ('add', 'save', 'remove'):
            writer(name, table, fields, types, op)


if __name__ == '__main__':
    main()
