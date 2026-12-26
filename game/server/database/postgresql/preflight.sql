-- guard.sql holds the installation lock. Check before making any changes,
-- even if a different client checked this connection before the build.
select to_regclass('public.version_number') is null as fresh,
       :'action' in ('preflight', 'initialize', 'install') as allow_empty,
       :'major'::int not in (0, current_setting('server_version_num')::int / 10000) as wrong_major \gset
\if :wrong_major
    do $$ begin raise exception 'Connected to the wrong PostgreSQL major version'; end $$;
\endif
\if :fresh
    \if :allow_empty
        do $$
        begin
            if not has_schema_privilege('public', 'CREATE') or
               not has_database_privilege(current_database(), 'TEMP') then
                raise exception 'SWG needs CREATE on public and TEMP on this database';
            end if;
        end $$;
    \else
        do $$ begin raise exception 'Expected an existing SWG world. Check the database and volume before starting or updating'; end $$;
    \endif
\else
    \ir check.sql
    select :'action' <> 'cluster' and not exists (
        select from cluster_list where name = :'cluster'
    ) as wrong_cluster \gset
    \if :wrong_cluster
        do $$ begin raise exception 'Configured cluster does not exist. Match SWG_CLUSTER to the saved cluster_list name'; end $$;
    \endif
\endif
