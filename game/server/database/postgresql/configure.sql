select :'fresh'::boolean or :'action' = 'limits' as set_limits,
       :'fresh'::boolean or :'action' in ('boot', 'cluster', 'initialize') as set_cluster \gset
\if :set_limits
    update default_char_limits set account_limit = :'account_limit'::integer, cluster_limit = :'cluster_limit'::integer;
    update default_character_slots set num_slots = :'slots'::integer where character_type_id = 1;
\endif
\if :set_cluster
    select login_register_new_cluster(:'cluster', :'address');
    update cluster_list set address = :'address' where name = :'cluster';
\endif
