--TEST--
SharedTable: no insert into a table that evicts walks over it, and purge() takes no memory
--SKIPIF--
<?php
if (!is_readable('/proc/self/statm')) die("skip needs /proc/self/statm");
if (getenv('USE_ZEND_ALLOC') === '0') die("skip measures time and memory");
?>
--FILE--
<?php

use Async\SharedTable;

const ROWS = 1 << 17;

// Every row is renewed after the time it was first given is noted, so all those notes are too early.
$table = new SharedTable(ROWS);
$table->column('n', SharedTable::TYPE_INT);
$table->create(evict: true);
for ($i = 0; $i < ROWS; $i++) {
    $table->set("k$i", [], 0.2);
    $table->expire("k$i", 3600);
}
usleep(250_000);

$slowest = 0;
$refused = 0;
for ($i = 0; $i < 1000; $i++) {
    $start = hrtime(true);
    $refused += !$table->set("new$i", [], 3600);
    $slowest = max($slowest, hrtime(true) - $start);
}
$start = hrtime(true);
iterator_count($table);
$walk = hrtime(true) - $start;
var_dump($refused, count($table), $slowest < $walk / 4);

// purge() and clear() do not touch the places of rows nobody wrote.
$table = new SharedTable(1 << 16);
$table->column('v', SharedTable::TYPE_STRING, 4096);
$table->create();
$megabytes = static fn(): int => intdiv((int) explode(' ', file_get_contents('/proc/self/statm'))[1] * 4096, 1 << 20);
for ($i = 0; $i < 2000; $i++) {
    $table->set("k$i", ['v' => 'x'], 0.001);
}
usleep(5000);
$before = $megabytes();
var_dump($table->purge() > 1000, count($table));
$table->clear();
var_dump($megabytes() - $before < 50);
?>
--EXPECT--
int(0)
int(131072)
bool(true)
bool(true)
int(0)
bool(true)
