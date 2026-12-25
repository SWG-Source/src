#!/usr/bin/env python3
"""Emit transactional tests for every generated snapshot signature."""
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from generate_objects import definitions


def value(field, typ, index, phase):
    if field == 'object_id':
        return '9007199254740993'
    if phase == 'delta':
        return {'x': '6.25', 'account_num_lots': '4', 'house_id': '918273',
                'posture': '12'}.get(field, 'null')
    if field in ('deleted', 'contained_by'):
        return '0'
    if field == 'station_id':
        return '-2147483648'
    # Different data in adjacent columns catches transpositions even for
    # otherwise identical signatures. Include an encoded NUL in every string.
    i = index + (101 if phase == 'save' else 1)
    return {'char': "'Y'" if i % 2 else "'N'",
            'varchar': "'Étoile,{{}}{}' || chr(92) || chr(983040) || 'end'".format(i),
            'integer': str(i), 'bigint': str(9007199254740993 + i),
            'double precision': str(i + 0.125)}[typ]


print("""begin;
select loader_ensure_list();
insert into pg_temp.object_list values (9007199254740993, 1);
do $test$ begin""")
for name, load, table, fields, types in definitions():
    expected = {}
    for phase in ('add', 'delta', 'save'):
        arrays = []
        for i, f in enumerate(fields):
            v = value(f, types[f], i, phase)
            arrays.append('array[{}]::{}[]'.format(v, types[f]))
            if v != 'null':
                expected[f] = '0' if f == 'cache_version' else v
        if table == 'objects':
            expected['container_level'] = '1'
        op = 'add' if phase == 'add' else 'save'
        print('perform persister_{}_{}({}, 1);'.format(op, name, ', '.join(arrays)))
        checks = ['{} is not distinct from ({})'.format(f, v) for f, v in expected.items()]
        print("""if (select count(*) from loader_load_{}() where {}) <> 1
    then raise exception 'Failed {} for {}'; end if;""".format(load, ' and '.join(checks), phase, load))

print("""
begin
    perform persister_remove_object(array[9007199254740993], 2);
    raise exception 'Accepted an invalid batch';
exception when raise_exception then
    if sqlerrm not like 'Inconsistent SWG batch%' then raise; end if;
end;
""")
# One statement may contain two changes to the same object. A single
# UPDATE ... FROM loses one change, while a plain UPSERT raises 21000.
for name, load, table, fields, types in definitions():
    for op in ('add', 'save'):
        arrays = []
        for i, f in enumerate(fields):
            a = b = value(f, types[f], i, 'delta' if op == 'save' else op)
            if (name, f, op) == ('object', 'x', 'save'):
                a, b = '7.25', 'null'
            if (name, f, op) == ('object', 'y', 'save'):
                a, b = 'null', '-2.5'
            if (name, f, op) == ('player_obj', 'skill_title', 'save'):
                a, b = "'first'", "'last'"
            arrays.append('array[{},{}]::{}[]'.format(a, b, types[f]))
        print('perform persister_{}_{}({}, 2);'.format(op, name, ', '.join(arrays)))
print("""
if not exists (select from loader_load_object() where x = 7.25 and y = -2.5)
   or not exists (select from loader_load_player_object() where skill_title = 'last') then
    raise exception 'Repeated object deltas were lost or applied out of order';
end if;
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
