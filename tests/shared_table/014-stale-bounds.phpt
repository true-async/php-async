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

// Microseconds of processor time: an insert that lost its turn to another process did not take longer.
function cpu_time(): int
{
    $usage = getrusage();

    return ($usage['ru_utime.tv_sec'] + $usage['ru_stime.tv_sec']) * 1_000_000
        + $usage['ru_utime.tv_usec'] + $usage['ru_stime.tv_usec'];
}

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
    $start = cpu_time();
    $refused += !$table->set("new$i", [], 3600);
    $slowest = max($slowest, cpu_time() - $start);
}
$start = cpu_time();
iterator_count($table);
$walk = cpu_time() - $start;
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
