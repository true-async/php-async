--TEST--
SharedTable: keys with one PHP hash do not share a bucket, incr takes a float with no int form
--FILE--
<?php

use Async\SharedTable;

$table = new SharedTable(1 << 14);
$table->column('n', SharedTable::TYPE_INT);
$table->column('f', SharedTable::TYPE_FLOAT);
$table->create();

$insert = static function (array $keys) use ($table): float {
    $start = hrtime(true);
    foreach ($keys as $key) {
        $table->set($key, []);
    }

    return hrtime(true) - $start;
};

// "Ez" and "FY" add the same to the hash of a PHP string.
$chosen = [];
$plain = [];
for ($i = 0; $i < 1 << 14; $i++) {
    $chosen[] = strtr(sprintf('%014b', $i), ['0' => 'Ez', '1' => 'FY']);
    $plain[] = sprintf('%028d', $i);
}

$usual = $insert($plain);
$table->clear();
var_dump($insert($chosen) < $usual * 20 + 1e8, count($table));

var_dump($table->incr($chosen[0], 'f', 1e19), $table->decr($chosen[0], 'f', 1e19), $table->incr($chosen[0], 'f', 2));
?>
--EXPECT--
bool(true)
int(16384)
float(1.0E+19)
float(0)
float(2)
