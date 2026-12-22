--TEST--
SharedTable: inserts into a full table do not walk over it while its rows expire one after another
--FILE--
<?php

use Async\SharedTable;

const ROWS = 1 << 16;
const INSERTS = 500;

function fill(callable $ttl): SharedTable
{
    $table = new SharedTable(ROWS);
    $table->column('n', SharedTable::TYPE_INT);
    $table->create();
    for ($i = 0; $i < ROWS; $i++) {
        $table->set("k$i", [], $ttl($i));
    }

    return $table;
}

// Rows written, and how many walks over the whole table one insert costs.
function insert(SharedTable $table, int $pause): array
{
    $stored = $time = 0;
    for ($i = 0; $i < INSERTS; $i++) {
        usleep($pause);
        $start = hrtime(true);
        $stored += $table->set("new$i", []);
        $time += hrtime(true) - $start;
    }

    $start = hrtime(true);
    for ($i = 0; $i < 20; $i++) {
        iterator_count($table);
    }
    $walk = (hrtime(true) - $start) / 20;

    return [$stored, $time / INSERTS / $walk];
}

echo "-- when an insert comes, the time of some row is over\n";
[$stored, $walks] = insert(fill(static fn (int $i): float => 0.1 + 100 * $i / ROWS), 1000);
var_dump($stored > 0, $walks < 0.02);

echo "-- the largest time to live\n";
$table = fill(static fn (int $i): float => $i === 7 ? 9999999999 : 0);
[$stored, $walks] = insert($table, 0);
var_dump($stored, $walks < 0.05, $table->ttl('k7'), $table->expire('k7', 8.9e9), $table->ttl('k7') > 8.8e9);
?>
--EXPECT--
-- when an insert comes, the time of some row is over
bool(true)
bool(true)
-- the largest time to live
int(0)
bool(true)
NULL
bool(true)
bool(true)
