-- Persistent format marker independent of replaceable routines. Keep this
-- outside the 79-table game schema copied from Oracle. SQL readers may use
-- encoded_nul when composing packed strings.
create or replace view public.swg_text_format as
    select 1 as version, chr(983040) as encoded_nul;

-- Escape a literal from SQL in the same way as the client and importer.
-- chr(983040) is an encoded NUL. A literal U+F0000..U+F00FF is four
-- separately encoded UTF-8 bytes. SQL text itself cannot contain NUL.
create or replace function public.swg_escape_text(value text)
returns text language plpgsql immutable strict parallel safe as $$
declare
    result text := '';
    ch text;
    octets bytea;
begin
    if value collate "C" !~ U&'[\+0F0000-\+0F00FF]' then
        return value;
    end if;
    for ch in select regexp_split_to_table(value, '') loop
        if ascii(ch) between 983040 and 983295 then
            octets := convert_to(ch, 'UTF8');
            for i in 0..3 loop
                result := result || chr(983040 + get_byte(octets, i));
            end loop;
        else
            result := result || ch;
        end if;
    end loop;
    return result;
end $$;
