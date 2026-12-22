--TEST--
SharedTable: a transfer that fails halfway gives back its reference to the table
--SKIPIF--
<?php
if (!PHP_ZTS) die("skip ZTS required");
if (!is_readable('/proc/self/statm')) die("skip needs /proc/self/statm");
if (getenv('USE_ZEND_ALLOC') === '0') die("skip the address space is not the script's own under valgrind");
?>
--FILE--
<?php

use Async\SharedTable;
use Async\ThreadChannel;

const MEGABYTE = 1 << 20;

function megabytes(): int
{
    return intdiv((int) file_get_contents('/proc/self/statm') * 4096, MEGABYTE);
}

$channel = new ThreadChannel(4);

$attempt = static function () use ($channel): string {
    // 128 rows of a megabyte: address space, which nobody writes to
    $table = new SharedTable(64);
    $table->column('s', SharedTable::TYPE_STRING, MEGABYTE);
    $table->create();
    $unfinished = new SharedTable(64);

    try {
        $channel->send([$table, $unfinished]);
    } catch (\Throwable $e) {
        return $e->getMessage();
    }

    return 'sent';
};

echo $attempt(), "\n";
$before = megabytes();
for ($i = 0; $i < 10; $i++) {
    $attempt();
}
var_dump(megabytes() - $before < 128);
?>
--EXPECT--
Cannot transfer an Async\SharedTable between threads before create()
bool(true)
