--TEST--
SharedTable: a row expires, and its place is used again
--FILE--
<?php

use Async\SharedTable;

$table = new SharedTable(64);
$table->column('n', SharedTable::TYPE_INT);
$table->create();

$table->set('short', ['n' => 1], 0.05);
$table->set('long', ['n' => 2], 100);
$table->set('forever', ['n' => 3]);
var_dump($table->get('short', 'n'), $table->ttl('long') > 99, $table->ttl('forever'), $table->ttl('none'));

usleep(60_000);
var_dump($table->get('short'), $table->exists('short'), $table->ttl('short'), count($table), $table->purge(), count($table));

echo "-- a missing row again: add, incr\n";
$table->set('short', ['n' => 5], 0.02);
usleep(30_000);
var_dump($table->update('short', ['n' => 6]), $table->incr('short', 'n'), $table->ttl('short'), count($table));

echo "-- incr and update keep the time, set lifts it\n";
$table->incr('long', 'n');
$table->update('long', ['n' => 9]);
var_dump($table->ttl('long') > 90);
$table->set('long', ['n' => 1]);
var_dump($table->ttl('long'), $table->expire('long', 50), $table->ttl('long') > 40, $table->expire('long', 0), $table->ttl('long'), $table->expire('none', 1));

echo "-- a full table makes room out of expired rows\n";
$table->clear();
var_dump(count($table));
for ($i = 0; $table->set("k$i", ['n' => $i], 0.05); $i++);
var_dump($i, $table->set('new', ['n' => 1]));
usleep(60_000);
var_dump($table->set('new', ['n' => 1]), $table->purge() < 64, count($table));
?>
--EXPECT--
int(1)
bool(true)
NULL
bool(false)
bool(false)
bool(false)
bool(false)
int(3)
int(1)
int(2)
-- a missing row again: add, incr
bool(false)
int(1)
NULL
int(3)
-- incr and update keep the time, set lifts it
bool(true)
NULL
bool(true)
bool(true)
bool(true)
NULL
bool(false)
-- a full table makes room out of expired rows
int(0)
int(64)
bool(false)
bool(true)
bool(true)
int(1)
