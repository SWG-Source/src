select :'fresh'::boolean or :'action' = 'limits' as set_limits,
       :'fresh'::boolean or :'action' in ('boot', 'cluster') as set_cluster \gset
\if :set_limits
    update default_char_limits set account_limit = :'account_limit'::integer, cluster_limit = :'cluster_limit'::integer;
    update default_character_slots set num_slots = :'slots'::integer where character_type_id = 1;
\endif
\if :set_cluster
    -- A typo in a migrated cluster name would create a second, empty roster.
    -- Only the explicit cluster command may add a second cluster.
    select :'action' = 'boot' and exists(select 1 from cluster_list)
           and not exists(select 1 from cluster_list where name = :'cluster') as wrong_cluster \gset
    \if :wrong_cluster
        do $$ begin
            raise exception 'Configured cluster does not exist. Match SWG_CLUSTER to the saved cluster_list name';
        end $$;
    \endif
    select login_register_new_cluster(:'cluster', :'address');
    update cluster_list set address = :'address' where name = :'cluster';
\endif
