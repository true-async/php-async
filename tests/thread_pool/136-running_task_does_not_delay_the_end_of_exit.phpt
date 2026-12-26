--TEST--
ThreadPool: exit() does not wait for a running task before the shutdown functions
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\delay;
use function Async\spawn;

$began = new ThreadChannel(1);
$gate = new ThreadChannel(1);
$pool = new ThreadPool(1);
$task = $pool->submit(static function () use ($began, $gate): void {
    $began->send(true);
    /* The shutdown function lets it end. */
    $gate->recv();
});
$began->recv();

register_shutdown_function(static function () use ($gate): void {
    echo "shutdown function\n";
    $gate->send(true);
});
spawn(static fn() => exit(0));
delay(3600000);
?>
--EXPECT--
shutdown function
