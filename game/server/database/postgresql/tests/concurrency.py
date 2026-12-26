#!/usr/bin/env python3
"""Exercise allocator and purchase locking on a scratch database (consumes IDs)."""
from concurrent.futures import ThreadPoolExecutor
import subprocess


def query(sql):
    return subprocess.check_output(
        ['psql', '-X', '-w', '-qAt', '-v', 'ON_ERROR_STOP=1', '-c', sql],
        universal_newlines=True).strip()


def worker(index):
    # Same call made by GetOIDsQuery. Each statement reserves a complete
    # committed block, including a deliberately different size per worker.
    size = 11 + index
    rows = query('select b.* from generate_series(1, 20) s(i) '
                 'cross join lateral objectidmanager_get_ids({} + i * 0) b'.format(size))
    blocks = []
    for row in rows.splitlines():
        count, first, last = map(int, row.split('|'))
        if last - first + 1 != count or count != size:
            raise RuntimeError('Incorrect block size: ' + row)
        blocks.append((first, last))
    return blocks


def check_allocator():
    if query('select count(*) from free_object_ids') != '1':
        raise RuntimeError('Expected an unused scratch allocator without recycled ranges')
    start = int(query('select start_id from free_object_ids'))
    with ThreadPoolExecutor(max_workers=8) as pool:
        blocks = sorted(block for result in pool.map(worker, range(8)) for block in result)
    if len(blocks) != 160:
        raise RuntimeError('Incomplete allocator result')
    for first, last in blocks:
        if first != start:
            raise RuntimeError('Gap or overlap at {}, expected {}'.format(first, start))
        start = last + 1
    if int(query('select start_id from free_object_ids')) != start:
        raise RuntimeError('Allocator watermark does not follow the last ID')
    print('Verified 160 non-overlapping blocks from 8 concurrent PostgreSQL sessions')


def check_purchases():
    wallet = int(query('insert into objects (object_id, bank_balance, cash_balance) '
                       'values (objectidmanager_get_single_id(), 90, 10) returning object_id'))
    try:
        statement = 'select persister_subtract_money_from_object({}, 60)'.format(wallet)
        with ThreadPoolExecutor(max_workers=8) as pool:
            results = sorted(pool.map(query, [statement] * 8))
        balance = query('select bank_balance, cash_balance from objects where object_id = {}'.format(wallet))
        if results != ['N'] * 7 + ['Y'] or balance != '30|10':
            raise RuntimeError('Incorrect concurrent purchase result: {} {}'.format(results, balance))
        print('Verified one successful purchase from 8 simultaneous attempts')
    finally:
        query('delete from objects where object_id = {}'.format(wallet))


if __name__ == '__main__':
    check_allocator()
    check_purchases()
