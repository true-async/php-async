--TEST--
SharedTable: a table that evicts always takes an insert, and keeps what is in use
--SKIPIF--
<?php
if (!PHP_ZTS) die("skip ZTS required");
?>
--FILE--
<?php

use Async\SharedTable;
use function Async\spawn_thread;
use function Async\await;

function table(int $size): SharedTable
{
    $table = new SharedTable($size);
    $table->column('n', SharedTable::TYPE_INT);
    $table->create(evict: true);

    return $table;
}

echo "-- rows in use stay\n";
$table = table(1000);
for ($i = 0; $i < 100; $i++) {
    $table->set("read$i", ['n' => $i]);
    $table->set("counted$i", []);
}
$refused = $lost = 0;
for ($i = 0; $i < 20000; $i++) {
    $refused += !$table->set("new$i", ['n' => $i]);
    // Each is used once in 100 inserts, and an insert deletes one row of a thousand.
    $lost += $table->get('read'.($i % 100), 'n') !== $i % 100;
    $lost += $table->incr('counted'.($i % 100), 'n') !== intdiv($i, 100) + 1;
}
var_dump($refused, $lost, count($table), $table->exists('new0'), $table->exists('new19999'));

echo "-- every way to touch a row keeps it, cmpset() does not\n";
$table = table(1000);
$table->set('expire', ['n' => 1], 60);
$table->set('add', ['n' => 1], 60);
$table->set('update', ['n' => 1], 60);
$table->set('cmpset', ['n' => 1], 60);
for ($i = 0; $i < 3000; $i++) {
    $table->set("page$i", [], 60);
    $table->expire('expire', 60);
    $table->add('add', ['n' => 2]);
    $table->update('update', ['n' => 1]);
    $table->cmpset('cmpset', ['n' => 1], ['n' => 1]);
}
var_dump($table->get('expire', 'n'), $table->get('add', 'n'), $table->get('update', 'n'), $table->exists('cmpset'));

echo "-- an expired row goes first\n";
$table = table(64);
for ($i = 0; $i < 63; $i++) {
    $table->set("k$i", []);
}
$table->set('short', [], 0.01);
$table->exists('short');
usleep(20_000);
$table->set('new', []);
$kept = 0;
for ($i = 0; $i < 63; $i++) {
    $kept += $table->exists("k$i");
}
var_dump($kept);

echo "-- a table where every row was just read, and one of a single row\n";
for ($i = 0; $i < 64; $i++) {
    foreach ($table as $key => $_) {
        $table->exists($key);
    }
    $refused += !$table->add("again$i", []);
}
$one = table(1);
for ($i = 0; $i < 100; $i++) {
    $refused += $one->incr("k$i", 'n') !== 1;
}
var_dump($refused, count($table), count($one));

echo "-- many threads\n";
$table = table(100);
$threads = [];
for ($t = 0; $t < 4; $t++) {
    $threads[] = spawn_thread(static function () use ($table, $t): array {
        mt_srand($t);
        $refused = $wrong = $largest = 0;
        for ($i = 0; $i < 50_000; $i++) {
            $n = mt_rand(0, 300);
            $refused += !$table->set("k$n", ['n' => $n], $n % 3 ? 0 : 0.0005);
            $n = mt_rand(0, 300);
            $found = $table->get("k$n", 'n');
            $wrong += $found !== false && $found !== $n;
            $largest = max($largest, count($table));
        }

        return [$refused, $wrong, $largest <= 100];
    });
}
foreach ($threads as $thread) {
    echo json_encode(await($thread)), "\n";
}
?>
--EXPECT--
-- rows in use stay
int(0)
int(0)
int(1000)
bool(false)
bool(true)
-- every way to touch a row keeps it, cmpset() does not
int(1)
int(1)
int(1)
bool(false)
-- an expired row goes first
int(63)
-- a table where every row was just read, and one of a single row
int(0)
int(64)
int(1)
-- many threads
[0,0,true]
[0,0,true]
[0,0,true]
[0,0,true]
