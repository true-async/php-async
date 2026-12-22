--TEST--
ThreadPool: a worker that reload() has retired cannot close the pool, neither by a fatal error nor by a failed boot
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;

$until = static function (callable $value, int $expected): void {
    for ($i = 0; $i < 1000 && $value() !== $expected; $i++) {
        delay(10);
    }
};

echo "-- fatal error in the last task of an old worker\n";
$gate = new ThreadChannel(1);
$pool = new ThreadPool(1, 4);
$last = $pool->submit(static function () use ($gate): void {
    $gate->recv();
    eval('class Broken { abstract function missing(); }');
});
$until($pool->getRunningCount(...), 1);
$reload = Async\spawn(static fn() => $pool->reload());
$until($pool->getWorkerCount(...), 2);
$gate->send(true);
await($reload);

try {
    await($last);
} catch (Async\ThreadTransferException $e) {
    echo get_class($e), "\n";
}

echo await($pool->submit(static fn() => 'served')), ', closed: ', var_export($pool->isClosed(), true), "\n";
$pool->close();

echo "-- an old worker is still in its bootloader\n";
$numbers = new ThreadChannel(8);
$codes = [];

for ($i = 0; $i < 5; $i++) {
    $numbers->send($i);
    $codes[] = new ThreadChannel(1);
}

$pool = new ThreadPool(2, 4, static function () use ($numbers, $codes): void {
    define('CODE', $codes[$numbers->recv()]->recv());

    if (CODE === 'bad') {
        throw new RuntimeException('late failure');
    }
});
$until($numbers->count(...), 3);
$codes[0]->send('old');
$reload = Async\spawn(static fn() => $pool->reload());
$codes[2]->send('new');
$codes[3]->send('new');
// The fourth boot comes in place of a worker that has left: the second one is retired by now.
$until($numbers->count(...), 1);
$codes[1]->send('bad');
await($reload);
echo await($pool->submit(static fn() => CODE)), ', closed: ', var_export($pool->isClosed(), true), "\n";
$pool->close();

echo "-- the last worker fails in its bootloader with a task of an unknown class queued\n";
class Job {}

$code = new ThreadChannel(4);
$pool = new ThreadPool(2, 4, static function () use ($code): void {
    if ($code->recv() === 'bad') {
        throw new RuntimeException('bad code');
    }
});
$code->send('good');
$code->send('good');
$until($code->count(...), 0);
$code->send('good');
$pool->reload();

// One new worker serves, the other still waits for its code.
try {
    await($pool->submit(static function (): void { exit(0); }));
} catch (Async\ThreadTransferException $e) {
    echo $e->getMessage(), "\n";
}

$until($pool->getWorkerCount(...), 1);
$tasks = [$pool->submit(static fn(Job $job) => 1, new Job), $pool->submit(static fn() => 2)];
$code->send('bad');

foreach ($tasks as $task) {
    try {
        await($task);
    } catch (Throwable $e) {
        echo '> ', get_class($e), "\n";
    }
}

echo 'closed: ', var_export($pool->isClosed(), true), "\n";
?>
--EXPECTF--
-- fatal error in the last task of an old worker
%AFatal error: Class Broken %a
Async\ThreadTransferException
served, closed: false
-- an old worker is still in its bootloader
%AFatal error: Uncaught RuntimeException: late failure in %a
new, closed: false
-- the last worker fails in its bootloader with a task of an unknown class queued
ThreadPool worker terminated via exit()
%AFatal error: Uncaught RuntimeException: bad code in %a
> RuntimeException
> RuntimeException
closed: true
