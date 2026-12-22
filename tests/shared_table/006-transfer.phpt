--TEST--
SharedTable: passed through a channel, dropped in transit, and refused before create()
--SKIPIF--
<?php
if (!PHP_ZTS) die("skip ZTS required");
?>
--FILE--
<?php

use Async\SharedTable;
use Async\ThreadChannel;
use function Async\spawn_thread;
use function Async\await;

$table = new SharedTable(64);
$table->column('n', SharedTable::TYPE_INT);

$channel = new ThreadChannel(4);
try {
    $channel->send($table);
} catch (\Throwable $e) {
    echo $e::class, ': ', $e->getMessage(), "\n";
}

$table->create();
$channel->send(['table' => $table, 'again' => $table]);

$thread = spawn_thread(static function () use ($channel): bool {
    $message = $channel->recv();
    $message['table']->set('from thread', ['n' => 42]);

    return $message['table'] === $message['again'];
});
var_dump(await($thread), $table->get('from thread', 'n'));

// The table outlives the thread that made it.
$made = await(spawn_thread(static function (): SharedTable {
    $table = new SharedTable(64);
    $table->column('s', SharedTable::TYPE_STRING, 10);
    $table->create();
    $table->set('k', ['s' => 'alive']);

    return $table;
}));
var_dump($made->get('k', 's'));

// A message nobody receives gives its reference back; valgrind and the leak checker look at it.
$channel->send($table);
unset($channel);
echo "Done\n";
?>
--EXPECTF--
%s: Cannot transfer an Async\SharedTable between threads before create()
bool(true)
int(42)
string(5) "alive"
Done
