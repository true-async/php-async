--TEST--
SharedTable: threads share the memory, and no operation is torn or lost
--SKIPIF--
<?php
if (!PHP_ZTS) die("skip ZTS required");
?>
--FILE--
<?php

use Async\SharedTable;
use function Async\spawn_thread;
use function Async\await;

$table = new SharedTable(100);
$table->column('n', SharedTable::TYPE_INT);
$table->column('a', SharedTable::TYPE_STRING, 300);
$table->column('b', SharedTable::TYPE_STRING, 300);
$table->create();
$table->set('stop', ['n' => 0]);

const THREADS = 4;

$workers = [];
for ($t = 0; $t < THREADS; $t++) {
    $workers[] = spawn_thread(static function () use ($table, $t): array {
        $torn = 0;
        $wrong = 0;
        $reads = 0;

        for ($i = 0; $i < 20000; $i++) {
            $table->incr('counter', 'n');

            // One row rewritten by every thread: both strings always come from one write.
            $text = str_repeat(chr(97 + ($i + $t) % 26), ($i * 7 + $t) % 300);
            $table->set('pair', ['a' => $text, 'b' => $text]);
            $row = $table->get('pair');
            $torn += $row['a'] !== $row['b'];

            // Rows that come and go, so that buckets change under the readers.
            $key = 'k'.($i % 90);
            if ($i % 3 === 0) {
                $table->del($key);
            } else {
                $table->set($key, ['n' => $i % 90, 'a' => $key]);
            }
            $other = 'k'.(($i * 31) % 90);
            $row = $table->get($other);
            if ($row !== false) {
                $reads++;
                $wrong += $row['a'] !== $other || $row['n'] !== (int) substr($other, 1);
            }
        }

        return [$torn, $wrong, $reads > 0];
    });
}

foreach ($workers as $worker) {
    echo json_encode(await($worker)), "\n";
}

var_dump($table->get('counter', 'n') === THREADS * 20000);

$rows = 0;
foreach ($table as $key => $row) {
    $rows++;
}
var_dump($rows === count($table));
?>
--EXPECT--
[0,0,true]
[0,0,true]
[0,0,true]
[0,0,true]
bool(true)
bool(true)
