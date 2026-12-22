--TEST--
ThreadPool: a bootloader with a capture no worker can load fails without a crash
--INI--
zend.exception_ignore_args=0
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;

// One snapshot of the bootloader is loaded by every worker, and each of them fails.
class OnlyInParent
{
    public static function make(array $rows): Closure
    {
        return static fn() => $rows;
    }
}

$rows = [str_repeat('a', 9), [1, 2, $argc]];
$inner = OnlyInParent::make($rows);
$pool = new ThreadPool(4, 16, static function () use ($inner, $rows) {});

for ($i = 0; $i < 6; $i++) {
    try {
        await($pool->submit(static fn() => 1));
        echo "completed\n";
    } catch (Throwable $e) {
        $refused = true;
    }
}

var_dump($refused);
echo "Done\n";
?>
--EXPECTF--
%Abool(true)%ADone%A
