--TEST--
ThreadPool: reload() whose bootloader fails throws, and the pool goes on with the workers it has
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;

$file = sys_get_temp_dir() . '/tp_reload_keeps_' . getmypid();

$booted = new ThreadChannel(16);

$boot = static function () use ($file, $booted): void {
    $code = file_get_contents($file);

    match ($code) {
        'exception' => throw new RuntimeException('bad code'),
        'exit' => exit(1),
        'fatal' => eval('class Broken { abstract function missing(); }'),
        'reference' => (static function (array $argument) {
            throw new LogicException('bad code with a reference');
        })([&$code]),
        default => define('VERSION', $code),
    };

    $booted->send($code);
};

foreach ([false, true] as $coroutine) {
    echo $coroutine ? "-- coroutine mode\n" : "-- one task at a time\n";
    file_put_contents($file, 'v1');
    $pool = new ThreadPool(2, bootloader: $boot, coroutine: $coroutine);
    $booted->recv();
    $booted->recv();
    $version = static fn(): string => await($pool->submit(static fn(): string => VERSION));
    echo $version(), "\n";

    foreach (['exception', 'exit', 'fatal', 'reference'] as $code) {
        file_put_contents($file, $code);

        try {
            $pool->reload();
            echo "reloaded\n";
        } catch (Throwable $e) {
            echo $code, ': ', get_class($e), ', ', strtok($e->getMessage(), '('), "\n";
        }

        echo $version(), ', closed: ', var_export($pool->isClosed(), true), "\n";
    }

    file_put_contents($file, 'v2');
    $pool->reload();
    $booted->recv();
    $booted->recv();
    echo $version(), ', ', $pool->getWorkerCount(), " workers\n";
    $pool->close();
}

unlink($file);
?>
--EXPECTF--
-- one task at a time
v1
exception: RuntimeException, bad code
v1, closed: false
exit: Async\ThreadTransferException, ThreadPool worker terminated via exit
v1, closed: false
%AFatal error: Class Broken %a
%Afatal: Async\ThreadTransferException, %a
v1, closed: false
reference: LogicException, bad code with a reference
v1, closed: false
v2, 2 workers
-- coroutine mode
v1
exception: RuntimeException, bad code
v1, closed: false
exit: Async\ThreadTransferException, ThreadPool worker terminated via exit
v1, closed: false
%AFatal error: Class Broken %a
%Afatal: Async\ThreadTransferException, %a
v1, closed: false
reference: LogicException, bad code with a reference
v1, closed: false
v2, 2 workers
