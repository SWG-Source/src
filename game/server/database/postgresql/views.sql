create or replace view objects_view as
select o.*, t.name as object_template
from objects o join object_templates t on t.id = o.object_template_id;

create or replace view object_variables_view as
select v.object_id, n.name, v.type, v.value, -1 as packed
from object_variables v join object_variable_names n on n.id = v.name_id
where v.detached = 0
union all
select o.object_id, v.name, v.type, v.value, v.packed
from objects o cross join lateral (values
    (o.objvar_0_name, o.objvar_0_type, o.objvar_0_value, 0),
    (o.objvar_1_name, o.objvar_1_type, o.objvar_1_value, 1),
    (o.objvar_2_name, o.objvar_2_type, o.objvar_2_value, 2),
    (o.objvar_3_name, o.objvar_3_type, o.objvar_3_value, 3),
    (o.objvar_4_name, o.objvar_4_type, o.objvar_4_value, 4),
    (o.objvar_5_name, o.objvar_5_type, o.objvar_5_value, 5),
    (o.objvar_6_name, o.objvar_6_type, o.objvar_6_value, 6),
    (o.objvar_7_name, o.objvar_7_type, o.objvar_7_value, 7),
    (o.objvar_8_name, o.objvar_8_type, o.objvar_8_value, 8),
    (o.objvar_9_name, o.objvar_9_type, o.objvar_9_value, 9),
    (o.objvar_10_name, o.objvar_10_type, o.objvar_10_value, 10),
    (o.objvar_11_name, o.objvar_11_type, o.objvar_11_value, 11),
    (o.objvar_12_name, o.objvar_12_type, o.objvar_12_value, 12),
    (o.objvar_13_name, o.objvar_13_type, o.objvar_13_value, 13),
    (o.objvar_14_name, o.objvar_14_type, o.objvar_14_value, 14),
    (o.objvar_15_name, o.objvar_15_type, o.objvar_15_value, 15),
    (o.objvar_16_name, o.objvar_16_type, o.objvar_16_value, 16),
    (o.objvar_17_name, o.objvar_17_type, o.objvar_17_value, 17),
    (o.objvar_18_name, o.objvar_18_type, o.objvar_18_value, 18),
    (o.objvar_19_name, o.objvar_19_type, o.objvar_19_value, 19)
) v(name, type, value, packed) where v.type >= 0;

create or replace view active_resources_data as
select r.resource_id, r.resource_name, r.resource_class, a.fields[1] as attribute_name, a.fields[2] as attribute_value
from resource_types r
cross join lateral regexp_matches(r.attributes, '([[:alpha:]_]+)[^[:alnum:]_]*([0-9]+)', 'g') a(fields)
where r.depleted_timestamp >= (select last_save_time from clock);
