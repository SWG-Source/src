create or replace function cm_loader_get_location_list()
returns setof auction_locations language plpgsql as $$
begin
    delete from auction_locations a where a.owner_id > 0 and not exists (
        select 1 from objects o where o.object_id = a.location_id and o.deleted = 0);
    -- Oracle SALES_TAX is NUMBER(20,0) and the reader binds int32. Older
    -- PostgreSQL databases also allowed fractional tax. Keep stored values
    -- intact and round those on read just as Oracle did on assignment.
    return query select a.location_id, a.owner_id, a.location_name,
        round(a.sales_tax::numeric)::integer::double precision, a.sales_tax_bank_id,
        a.empty_date, a.last_access_date, a.inactive_date, a.status, a.search_enabled, a.entrance_charge
        from auction_locations a;
end $$;

create or replace function cm_loader_get_auction_list()
returns table (creator_id bigint, min_bid integer, auction_timer integer, buy_now_price integer,
    user_description varchar, oob varchar, location_id bigint, item_id bigint, category integer,
    item_timer integer, item_name varchar, owner_id bigint, active integer, item_size bigint,
    object_template_id integer)
language sql stable as $$
    select creator_id, min_bid, auction_timer, buy_now_price, user_description, oob, location_id,
           item_id, category, item_timer, item_name, owner_id, active, item_size, object_template_id
    from market_auctions where object_template_id is not null
$$;

create or replace function cm_loader_get_bid_list()
returns setof market_auction_bids language sql stable as $$ select * from market_auction_bids $$;

create or replace function cm_loader_get_auction_attributes()
returns setof market_auction_attributes language sql stable as $$ select * from market_auction_attributes $$;

create or replace function cm_persister_insert_auction_locations(
    ids bigint[], names varchar[], owners bigint[], taxes double precision[], banks bigint[],
    empty_dates bigint[], access_dates bigint[], inactive_dates bigint[], statuses bigint[],
    searchable char[], charges integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(owners), cardinality(taxes),
        cardinality(banks), cardinality(empty_dates), cardinality(access_dates), cardinality(inactive_dates),
        cardinality(statuses), cardinality(searchable), cardinality(charges));
    if n > 1 and swg_repeated_ids(ids) then
        for i in 1..n loop
            perform cm_persister_insert_auction_locations(
                ids[i:i], names[i:i], owners[i:i], taxes[i:i], banks[i:i],
                empty_dates[i:i], access_dates[i:i], inactive_dates[i:i], statuses[i:i], searchable[i:i],
                charges[i:i], 1);
        end loop;
        return;
    end if;
    insert into auction_locations(location_id, location_name, owner_id, sales_tax, sales_tax_bank_id, empty_date,
        last_access_date, inactive_date, status, search_enabled, entrance_charge)
    select v.id, v.name, v.owner_id, round(v.tax::numeric)::integer, v.bank_id, v.empty_date, v.last_access,
           v.inactive, v.status, v.searchable, v.charge
    from unnest(ids, names, owners, taxes, banks, empty_dates, access_dates, inactive_dates, statuses, searchable, charges)
        v(id, name, owner_id, tax, bank_id, empty_date, last_access, inactive, status, searchable, charge)
    on conflict (location_id) do update set location_name = excluded.location_name, owner_id = excluded.owner_id,
        sales_tax = excluded.sales_tax, sales_tax_bank_id = excluded.sales_tax_bank_id, empty_date = excluded.empty_date,
        last_access_date = excluded.last_access_date, inactive_date = excluded.inactive_date, status = excluded.status,
        search_enabled = excluded.search_enabled, entrance_charge = excluded.entrance_charge;
end $$;

create or replace function cm_persister_update_auction_locations(
    ids bigint[], names varchar[], owners bigint[], taxes double precision[], banks bigint[],
    empty_dates bigint[], access_dates bigint[], inactive_dates bigint[], statuses bigint[],
    searchable char[], charges integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(owners), cardinality(taxes),
        cardinality(banks), cardinality(empty_dates), cardinality(access_dates), cardinality(inactive_dates),
        cardinality(statuses), cardinality(searchable), cardinality(charges));
    if n > 1 and swg_repeated_ids(ids) then
        for i in 1..n loop
            perform cm_persister_update_auction_locations(
                ids[i:i], names[i:i], owners[i:i], taxes[i:i], banks[i:i],
                empty_dates[i:i], access_dates[i:i], inactive_dates[i:i], statuses[i:i], searchable[i:i],
                charges[i:i], 1);
        end loop;
        return;
    end if;
    update auction_locations t set location_name = coalesce(v.name, t.location_name),
        owner_id = coalesce(v.owner_id, t.owner_id), sales_tax = coalesce(round(v.tax::numeric)::integer, t.sales_tax),
        sales_tax_bank_id = coalesce(v.bank_id, t.sales_tax_bank_id), empty_date = coalesce(v.empty_date, t.empty_date),
        last_access_date = coalesce(v.last_access, t.last_access_date),
        inactive_date = coalesce(v.inactive, t.inactive_date), status = coalesce(v.status, t.status),
        search_enabled = coalesce(v.searchable, t.search_enabled), entrance_charge = coalesce(v.charge, t.entrance_charge)
    from unnest(ids, names, owners, taxes, banks, empty_dates, access_dates, inactive_dates, statuses, searchable, charges)
        v(id, name, owner_id, tax, bank_id, empty_date, last_access, inactive, status, searchable, charge)
    where t.location_id = v.id;
end $$;

create or replace function cm_persister_insert_market_auctions(
    ids bigint[], owners bigint[], creators bigint[], locations bigint[], bids integer[], prices integer[],
    timers integer[], oobs varchar[], descriptions varchar[], categories integer[], names varchar[],
    item_timers integer[], flags integer[], sizes bigint[], templates integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(owners), cardinality(creators),
        cardinality(locations), cardinality(bids), cardinality(prices), cardinality(timers), cardinality(oobs),
        cardinality(descriptions), cardinality(categories), cardinality(names), cardinality(item_timers),
        cardinality(flags), cardinality(sizes), cardinality(templates));
    if n > 1 and swg_repeated_ids(ids) then
        for i in 1..n loop
            perform cm_persister_insert_market_auctions(
                ids[i:i], owners[i:i], creators[i:i], locations[i:i], bids[i:i],
                prices[i:i], timers[i:i], oobs[i:i], descriptions[i:i], categories[i:i],
                names[i:i], item_timers[i:i], flags[i:i], sizes[i:i], templates[i:i], 1);
        end loop;
        return;
    end if;
    insert into market_auctions(item_id, owner_id, creator_id, location_id, min_bid, buy_now_price, auction_timer,
        oob, user_description, category, item_name, item_timer, active, item_size, object_template_id)
    select * from unnest(ids, owners, creators, locations, bids, prices, timers, oobs, descriptions,
                         categories, names, item_timers, flags, sizes, templates)
    on conflict (item_id) do update set owner_id = excluded.owner_id, creator_id = excluded.creator_id,
        location_id = excluded.location_id, min_bid = excluded.min_bid, buy_now_price = excluded.buy_now_price,
        auction_timer = excluded.auction_timer, oob = excluded.oob, user_description = excluded.user_description,
        category = excluded.category, item_name = excluded.item_name, item_timer = excluded.item_timer,
        active = excluded.active, item_size = excluded.item_size, object_template_id = excluded.object_template_id;
end $$;

create or replace function cm_persister_update_market_auctions(
    ids bigint[], owners bigint[], flags integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(owners), cardinality(flags));
    if n > 1 and swg_repeated_ids(ids) then
        for i in 1..n loop
            perform cm_persister_update_market_auctions(
                ids[i:i], owners[i:i], flags[i:i], 1);
        end loop;
        return;
    end if;
    update market_auctions t set owner_id = coalesce(v.owner_id, t.owner_id), active = coalesce(v.active, t.active)
    from unnest(ids, owners, flags) v(id, owner_id, active) where t.item_id = v.id;
end $$;

create or replace function cm_persister_insert_market_auction_bids(
    ids bigint[], bidders bigint[], bids integer[], maxima integer[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(bidders), cardinality(bids), cardinality(maxima));
    if n > 1 and swg_repeated_ids(ids) then
        for i in 1..n loop
            perform cm_persister_insert_market_auction_bids(
                ids[i:i], bidders[i:i], bids[i:i], maxima[i:i], 1);
        end loop;
        return;
    end if;
    insert into market_auction_bids(item_id, bidder_id, bid, max_proxy_bid)
    select * from unnest(ids, bidders, bids, maxima)
    on conflict (item_id) do update
    set bidder_id = excluded.bidder_id, bid = excluded.bid, max_proxy_bid = excluded.max_proxy_bid;
end $$;

create or replace function cm_persister_insert_auction_attributes(
    ids bigint[], names varchar[], vals varchar[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids), cardinality(names), cardinality(vals));
    insert into market_auction_attributes(item_id, attribute_name, attribute_value)
    select * from unnest(ids, names, vals)
    -- Oracle ignores duplicate attributes, including repeats in one listing.
    on conflict (item_id, attribute_name) do nothing;
end $$;

-- The location -> auction -> bid/attribute keys all cascade on delete.
create or replace function cm_persister_delete_auction_locations(ids bigint[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids));
    delete from auction_locations where location_id = any(ids);
end $$;

create or replace function cm_persister_delete_market_auctions(ids bigint[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids));
    delete from market_auctions where item_id = any(ids);
end $$;

create or replace function cm_persister_delete_market_auction_bids(ids bigint[], n integer)
returns void language plpgsql as $$
begin
    perform swg_check_batch(n, cardinality(ids));
    delete from market_auction_bids where item_id = any(ids);
end $$;
