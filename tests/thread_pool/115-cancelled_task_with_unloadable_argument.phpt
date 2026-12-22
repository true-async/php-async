--TEST--
ThreadPool: a cancelled task with an argument the worker cannot load does not end the worker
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

class OnlyInParent
{
    public $value = 1;
}

$pool = new ThreadPool(1);
$busy = $pool->submit(static function () {
    usleep(60000);

    return 'busy';
});

// Given up before the worker takes it, with an argument of a class the worker does not know.
$future = $pool->submit(static fn($argument) => 1, new OnlyInParent);
$future->cancel();
unset($future);

echo await($busy), "\n";
echo await($pool->submit(static fn() => 'the worker is alive')), "\n";
?>
--EXPECT--
busy
the worker is alive
