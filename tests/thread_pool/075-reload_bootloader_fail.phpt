--TEST--
ThreadPool - reload() returns when replacements die in their bootloader, and the pool goes on
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;

$file = sys_get_temp_dir() . '/tp_reload_bf_' . getmypid();
@unlink($file);

// Marks the boot, then dies if it is the third or the fifth one, the fifth not before it is told to.
$gate = new ThreadChannel(1);
$boot = static function () use ($file, $gate): void {
    $handle = fopen($file, 'a');
    flock($handle, LOCK_EX);
    fwrite($handle, 'x');
    fflush($handle);
    $number = fstat($handle)['size'];
    fclose($handle);

    if ($number === 5) {
        $gate->recv();
    }

    if ($number === 3 || $number === 5) {
        exit(1);
    }
};

// Workers boot and leave on their own OS threads: wait for the number, not for a time.
$until = static function (callable $value, int $expected): int {
    $deadline = microtime(true) + 30.0;

    while ($value() !== $expected && microtime(true) < $deadline) {
        delay(10);
    }

    return $value();
};
$marks = static function () use ($file): int {
    clearstatcache();

    return is_file($file) ? filesize($file) : 0;
};

$pool = new ThreadPool(2, 4, $boot);
echo $until($marks, 2), " boots\n";

// The first replacement dies: the old workers stay.
try {
    $pool->reload();
} catch (Async\ThreadTransferException $e) {
    echo $e->getMessage(), "\n";
}

echo $marks(), " boots, ", $until($pool->getWorkerCount(...), 2), " workers\n";
echo await($pool->submit(static fn() => 'served')), "\n";

// The second one dies: the pool has a worker less, until the next reload().
$pool->reload();
echo "reload returned\n";
$gate->send(true);
$workers = $until($pool->getWorkerCount(...), 1);
echo $marks(), " boots, $workers workers\n";
echo await($pool->submit(static fn() => 'served')), "\n";

$pool->reload();
echo $until($marks, 7), " boots, ", $until($pool->getWorkerCount(...), 2), " workers\n";
$pool->close();
unlink($file);
?>
--EXPECTF--
2 boots
ThreadPool worker terminated via exit()
3 boots, 2 workers
served
reload returned
%AWarning: %SThreadPool::reload(): a new worker ended in its bootloader by exit() in %a
5 boots, 1 workers
served
7 boots, 2 workers
