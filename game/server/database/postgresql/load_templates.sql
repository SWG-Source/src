-- Skip the entire COPY stream when the table has already been populated.
-- A false psql conditional around raw COPY data would still parse the \. line.
select :'action' = 'templates' or not exists(select 1 from object_templates) as load_templates \gset
\if :load_templates
    \i :template_file
\endif
