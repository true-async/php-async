--TEST--
SharedTable: keys of one bucket, a full table, and the places of deleted rows
--FILE--
<?php

use Async\SharedTable;

$table = new SharedTable(100);
$table->column('n', SharedTable::TYPE_INT);
$table->create();

$expected = [];
mt_srand(5);
for ($i = 0; $i < 20000; $i++) {
    $key = 'k'.mt_rand(0, 150);
    if (mt_rand(0, 2) === 0) {
        if ($table->del($key) !== isset($expected[$key])) {
            die("del $key differs at $i");
        }
        unset($expected[$key]);
    } elseif ($table->set($key, ['n' => $i])) {
        $expected[$key] = ['n' => $i];
    } elseif (isset($expected[$key])) {
        die("set of an existing $key failed at $i");
    }
    if (count($table) !== count($expected)) {
        die("count differs at $i");
    }
}

$found = iterator_to_array($table);
ksort($found);
ksort($expected);
var_dump($found === $expected, count($found) > 64);

echo "-- deleting while iterating meets every row once\n";
$seen = [];
foreach ($table as $key => $row) {
    $seen[$key] = ($seen[$key] ?? 0) + 1;
    $table->del($key);
}
var_dump(count($seen) === count($expected), max($seen), count($table));

echo "-- every place is free again\n";
for ($i = 0; $i < 10000 && $table->set("x$i", []); $i++);
$first = $i;
$table->clear();
for ($i = 0; $i < 10000 && $table->set("x$i", []); $i++);
var_dump($first, $i);
?>
--EXPECT--
bool(true)
bool(true)
-- deleting while iterating meets every row once
bool(true)
int(1)
int(0)
-- every place is free again
int(100)
int(100)
