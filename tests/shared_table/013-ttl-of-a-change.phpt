--TEST--
SharedTable: cmpset, update and incr take a time to live
--FILE--
<?php

use Async\SharedTable;

$table = new SharedTable(10);
$table->column('n', SharedTable::TYPE_INT);
$table->create();
$table->set('k', ['n' => 1], 100);
$ttl = static fn(string $key): string => json_encode(($left = $table->ttl($key)) === null ? null : (int) ceil($left));

echo "-- left out or null keeps it\n";
var_dump($table->cmpset('k', ['n' => 1], ['n' => 2]), $table->cmpset('k', ['n' => 2], ['n' => 3], null), $table->update('k', ['n' => 4], null), $ttl('k'));

echo "-- a value and its time in one step\n";
var_dump($table->cmpset('k', ['n' => 4], ['n' => 5], 50), $ttl('k'));
var_dump($table->cmpset('k', ['n' => 4], ['n' => 6], 10), $ttl('k'), $table->get('k', 'n'));
var_dump($table->update('k', ['n' => 7], ttl: 20), $ttl('k'));

echo "-- 0 lifts it\n";
var_dump($table->cmpset('k', ['n' => 7], ['n' => 8], 0), $ttl('k'));
var_dump($table->update('k', [], 30), $ttl('k'), $table->update('k', [], 0), $ttl('k'));

echo "-- incr gives it to a row it creates only\n";
var_dump($table->incr('hits', 'n', 1, 60), $ttl('hits'), $table->incr('hits', 'n', ttl: 5), $ttl('hits'), $table->decr('k', 'n', 1, 5), $ttl('k'));

foreach ([
    static fn() => $table->update('k', [], -1),
    static fn() => $table->cmpset('k', ['n' => 1], [], -1),
    static fn() => $table->incr('k', 'n', 1, NAN),
] as $call) {
    try {
        $call();
    } catch (\ValueError $e) {
        echo $e->getMessage(), "\n";
    }
}
?>
--EXPECT--
-- left out or null keeps it
bool(true)
bool(true)
bool(true)
string(3) "100"
-- a value and its time in one step
bool(true)
string(2) "50"
bool(false)
string(2) "50"
int(5)
bool(true)
string(2) "20"
-- 0 lifts it
bool(true)
string(4) "null"
bool(true)
string(2) "30"
bool(true)
string(4) "null"
-- incr gives it to a row it creates only
int(1)
string(2) "60"
int(2)
string(2) "60"
int(7)
string(4) "null"
Async\SharedTable::update(): Argument #3 ($ttl) must be greater than or equal to 0
Async\SharedTable::cmpset(): Argument #4 ($ttl) must be greater than or equal to 0
Async\SharedTable::incr(): Argument #4 ($ttl) must be greater than or equal to 0
