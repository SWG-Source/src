#!/usr/bin/env python3
"""Emit transactional tests for every generated snapshot signature."""
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from generate_objects import definitions


def value(field, typ, delta):
    if field == 'object_id':
        return '9007199254740993'
    if delta:
        return {'x': '6.25', 'account_num_lots': '4', 'house_id': '918273',
                'posture': '12'}.get(field, 'null')
    if field in ('deleted', 'contained_by'):
        return '0'
    if field == 'station_id':
        return '-2147483648'
    if field == 'object_name':
        return "'Étoile,{}' || chr(92)"
    return {'char': "'Y'", 'varchar': "'abc'", 'integer': '7',
            'bigint': '8589934592', 'double precision': '1.5'}[typ]


print("""begin;
select loader_ensure_list();
insert into pg_temp.object_list values (9007199254740993, 1);
do $test$ begin""")
for name, load, table, fields, types in definitions():
    for op in ('add', 'save'):
        arrays = ['array[{}]::{}[]'.format(value(f, types[f], op == 'save'), types[f])
                  for f in fields]
        print('perform persister_{}_{}({}, 1);'.format(op, name, ', '.join(arrays)))
    print("""if (select count(*) from loader_load_{0}() where object_id = 9007199254740993) <> 1
    then raise exception 'Failed to load {0}'; end if;""".format(load))

print("""
if not exists (select 1 from loader_load_object() where x = 6.25 and y = 1.5 and cache_version = 0
    and object_name = 'Étoile,{}' || chr(92) and container_level = 1) then
    raise exception 'Bad base object delta';
end if;
if not exists (select 1 from loader_load_player_object() where station_id = -2147483648
    and account_num_lots = 4 and house_id = 918273 and skill_title = 'abc') then
    raise exception 'Bad player delta or account join';
end if;
if not exists (select 1 from loader_load_creature_object() where posture = 12 and rank = 7) then
    raise exception 'Bad creature delta';
end if;
begin
    perform persister_remove_object(array[9007199254740993], 2);
    raise exception 'Accepted an invalid batch';
exception when raise_exception then
    if sqlerrm not like 'Inconsistent SWG batch%' then raise; end if;
end;
""")
for name, load, table, fields, types in definitions():
    print("perform persister_remove_{}(array[9007199254740993], 1);".format(name))
    print("""if exists (select 1 from {0} where object_id = 9007199254740993)
    then raise exception 'Failed to remove {0}'; end if;""".format(table))

# Mixed deltas in a single batch must not shift an array when a value is
# omitted. Exercise enough rows to cross a typical native fetch boundary.
_, _, _, fields, types = next(d for d in definitions() if d[0] == 'object')
for op in ('add', 'save'):
    values = {'object_id': '9007199254740992 + i'}
    if op == 'add':
        values.update(x='i', y='-i', deleted='0', load_with='9007199254740992 + i')
    else:
        values.update(x='case when i % 2 = 0 then 2 * i end',
                      deleted='case when i % 3 = 0 then 5 end')
    arrays = ['array(select ({})::{} from generate_series(1, 1024) i order by i)'.format(
        values.get(f, 'null'), types[f]) for f in fields]
    print('perform persister_{}_object({}, 1024);'.format(op, ', '.join(arrays)))
print("""
if (select count(*) from objects o join generate_series(1, 1024) i on o.object_id = 9007199254740992 + i
    where o.y = -i and o.x = case when i % 2 = 0 and i % 3 <> 0 then 2 * i else i end
      and ((i % 3 = 0 and deleted = 5 and load_with is null and deleted_date is not null)
        or (i % 3 <> 0 and deleted = 0 and load_with = object_id))) <> 1024 then
    raise exception 'Incorrect mixed snapshot batch';
end if;
""")
print("end $test$;\nrollback;")
