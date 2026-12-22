--TEST--
SharedTable: a full table takes the place of any expired row, and never counts past its size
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
    $table->create();

    return $table;
}

echo "-- a refused insert does not delay the reuse of rows that expire right after it\n";
$table = table(64);
for ($i = 0; $i < 64; $i++) {
    $table->set("k$i", [], 0.05);
}
var_dump($table->set('early', []));
usleep(60_000);
for ($i = 0; $i < 100 && $table->set("n$i", []); $i++);
var_dump($i, count($table));

echo "-- one expired row among many in a table of several slices\n";
$table = table(1000);
for ($i = 0; $i < 999; $i++) {
    $table->set("k$i", [], $i % 2 ? 100 : 0);
}
$table->set('short', [], 0.01);
usleep(20_000);
var_dump($table->set('a', []), $table->set('b', []), $table->exists('a'), count($table));

echo "-- a shorter time given later is noticed\n";
var_dump($table->expire('a', 0.01));
usleep(20_000);
var_dump($table->incr('c', 'n'), $table->incr('d', 'n'));

echo "-- refused inserts of other threads\n";
$table = table(10);
for ($i = 0; $i < 10; $i++) {
    $table->set("k$i", []);
}
$threads = [];
for ($t = 0; $t < 2; $t++) {
    $threads[] = spawn_thread(static function () use ($table, $t): int {
        $written = 0;
        for ($i = 0; $i < 100_000; $i++) {
            $written += $table->set("new$t", []);
        }

        return $written;
    });
}
$threads[] = spawn_thread(static function () use ($table): int {
    $largest = 0;
    for ($i = 0; $i < 100_000; $i++) {
        $largest = max($largest, count($table));
    }

    return $largest;
});
foreach ($threads as $thread) {
    var_dump(await($thread));
}

echo "-- inserts, deletes and expiry in a full table\n";
$table = table(64);
$threads = [];
for ($t = 0; $t < 4; $t++) {
    $threads[] = spawn_thread(static function () use ($table, $t): void {
        mt_srand($t);
        for ($i = 0; $i < 50_000; $i++) {
            $key = 'k'.mt_rand(0, 200);
            match (mt_rand(0, 3)) {
                0 => $table->del($key),
                1 => $table->set($key, ['n' => $i], 0.0001),
                2 => $table->set($key, ['n' => $i]),
                3 => $table->expire($key, 0.0001),
            };
        }
    });
}
foreach ($threads as $thread) {
    await($thread);
}
usleep(1000);
$table->purge();
var_dump(count($table) === iterator_count($table));
$table->clear();
for ($i = 0; $i < 100 && $table->set("n$i", []); $i++);
var_dump($i);
?>
--EXPECT--
-- a refused insert does not delay the reuse of rows that expire right after it
bool(false)
int(64)
int(64)
-- one expired row among many in a table of several slices
bool(true)
bool(false)
bool(true)
int(1000)
-- a shorter time given later is noticed
bool(true)
int(1)
bool(false)
-- refused inserts of other threads
int(0)
int(0)
int(10)
-- inserts, deletes and expiry in a full table
bool(true)
int(64)
