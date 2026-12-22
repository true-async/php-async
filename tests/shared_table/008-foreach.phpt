--TEST--
SharedTable: every foreach has a place of its own
--FILE--
<?php

use Async\SharedTable;
use function Async\spawn;
use function Async\await_all_or_fail;
use function Async\delay;

$table = new SharedTable(10);
$table->column('n', SharedTable::TYPE_INT);

try {
    foreach ($table as $row) {
    }
} catch (\Error $e) {
    echo $e->getMessage(), "\n";
}

$table->create();
foreach (['a', 'b', 'c'] as $n => $key) {
    $table->set($key, ['n' => $n]);
}

echo "-- nested\n";
$pairs = [];
foreach ($table as $outer => $_) {
    foreach ($table as $inner => $row) {
        $pairs[] = "$outer$inner{$row['n']}";
    }
}
sort($pairs);
echo implode(' ', $pairs), "\n";

echo "-- two coroutines\n";
$walk = static function () use ($table): string {
    $keys = [];
    foreach ($table as $key => $row) {
        $keys[] = $key;
        delay(1);
    }
    sort($keys);

    return implode($keys);
};
echo implode(' ', await_all_or_fail([spawn($walk), spawn($walk)])), "\n";

echo "-- the methods beside a foreach\n";
$keys = [];
for ($table->rewind(); $table->valid(); $table->next()) {
    foreach ($table as $_) {
    }
    $keys[$table->key()] = $table->current()['n'];
}
ksort($keys);
echo json_encode($keys), "\n";

echo "-- the loop keeps the table\n";
$made = static function (): SharedTable {
    $table = new SharedTable(1);
    $table->column('n', SharedTable::TYPE_INT);
    $table->create();
    $table->set('only', ['n' => 1]);

    return $table;
};
foreach ($made() as $key => $row) {
    $row['n']++;
    echo $key, ' ', json_encode($row), "\n";
}

try {
    foreach ($table as &$row) {
    }
} catch (\Error $e) {
    echo $e->getMessage(), "\n";
}
?>
--EXPECT--
The table is not created: call create() first
-- nested
aa0 ab1 ac2 ba0 bb1 bc2 ca0 cb1 cc2
-- two coroutines
abc abc
-- the methods beside a foreach
{"a":0,"b":1,"c":2}
-- the loop keeps the table
only {"n":2}
An iterator cannot be used with foreach by reference
