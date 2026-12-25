-- Do not parse COPY data in a skipped conditional. Boot can fill an empty
-- table, but only the explicit templates action can remove local additions.
select :'action' in ('templates', 'refresh', 'update') or
       not exists(select from object_templates) as load_templates,
       :'action' = 'templates' as replace_templates \gset
\if :load_templates
    create temporary table swg_templates (like object_templates) on commit drop;
    \set swg_expected_rows 0
    \i :template_file
    select :'swg_expected_rows'::bigint > 0 and
           count(*) = :'swg_expected_rows'::bigint as complete from swg_templates \gset
    \if :complete
        lock table object_templates in share row exclusive mode;
        \if :replace_templates
            delete from object_templates;
        \endif
        -- Identical entries are already installed. A conflicting name for
        -- an existing CRC must fail the transaction instead of overwriting it.
        insert into object_templates(id, name)
        select s.id, s.name from swg_templates s
        where not exists (select from object_templates o where o.id = s.id and o.name = s.name);
    \else
        do $$ begin raise exception 'Incomplete template list. No templates loaded'; end $$;
    \endif
\endif
