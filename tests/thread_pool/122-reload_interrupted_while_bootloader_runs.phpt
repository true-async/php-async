--TEST--
ThreadPool: reload() is cancelled, the pool is closed or loses its workers while the new bootloader runs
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
use function Async\spawn;

// A pool of two whose workers take their code from the channel: a boot lasts until there is some.
$start = static function (): array {
    $code = new ThreadChannel(8);
    $pool = new ThreadPool(2, 4, static function () use ($code): void {
        define('VERSION', $code->recv());

        if (VERSION === 'bad') {
            throw new RuntimeException('bad code');
        }
    });
    $code->send('v1');
    $code->send('v1');

    return [$pool, $code];
};

$answer = static function (callable $wait): string {
    try {
        return (string) $wait();
    } catch (Throwable $e) {
        return get_class($e) . ': ' . $e->getMessage();
    }
};

$until = static function (callable $value, int $expected): int {
    for ($i = 0; $i < 1000 && $value() !== $expected; $i++) {
        delay(10);
    }

    return $value();
};

$reload = static function (ThreadPool $pool) use ($answer): string {
    return $answer(static function () use ($pool): string {
        $pool->reload();

        return 'reloaded';
    });
};

echo "-- cancelled\n";
[$pool, $code] = $start();
$until($code->count(...), 0);
$cancelled = spawn($reload, $pool);
$until($pool->getWorkerCount(...), 3);
$cancelled->cancel();
echo strtok($answer(static fn() => await($cancelled)), ':'), "\n";
echo await($pool->submit(static fn() => VERSION)), "\n";
$code->send('late');
echo $until($pool->getWorkerCount(...), 2), " workers\n";

for ($i = 0; $i < 2; $i++) {
    $code->send('v2');
}

echo $reload($pool), "\n";
echo await($pool->submit(static fn() => VERSION)), ', ', $until($pool->getWorkerCount(...), 2), " workers\n";
$pool->close();

echo "-- closed\n";
[$pool, $code] = $start();
$until($code->count(...), 0);
$closed = spawn($reload, $pool);
$until($pool->getWorkerCount(...), 3);
$pool->close();
$code->send('v2');
echo await($closed), "\n";
echo $until($pool->getWorkerCount(...), 0), " workers\n";

foreach (['v2', 'bad'] as $new) {
    echo "-- every worker exits, then comes $new\n";
    [$pool, $code] = $start();
    $until($code->count(...), 0);
    $reloading = spawn($reload, $pool);
    $until($pool->getWorkerCount(...), 3);

    for ($i = 0; $i < 2; $i++) {
        echo $answer(static fn() => await($pool->submit(static function (): void { exit(0); }))), "\n";
    }

    $until($pool->getWorkerCount(...), 1);
    $left = $pool->submit(static fn() => VERSION);
    $code->send($new);
    $code->send($new);
    $outcome = await($reloading);
    echo "> $outcome\n";
    echo '> ', $answer(static fn() => await($left)), "\n";
    echo '> ', $answer(static fn() => await($pool->submit(static fn() => VERSION))), "\n";
    echo '> ', $until($pool->getWorkerCount(...), $new === 'bad' ? 0 : 2), ' workers, closed: ',
        var_export($pool->isClosed(), true), "\n";
    $pool->close();
}
?>
--EXPECTF--
-- cancelled
Async\AsyncCancellation
v1
2 workers
reloaded
v2, 2 workers
-- closed
reloaded
0 workers
-- every worker exits, then comes v2
Async\ThreadTransferException: ThreadPool worker terminated via exit()
Async\ThreadTransferException: ThreadPool worker terminated via exit()
> reloaded
> Async\AsyncCancellation: ThreadPool task was cancelled before execution
> v2
> 2 workers, closed: false
-- every worker exits, then comes bad
Async\ThreadTransferException: ThreadPool worker terminated via exit()
Async\ThreadTransferException: ThreadPool worker terminated via exit()
%AFatal error: Uncaught RuntimeException: bad code in %a
> RuntimeException: bad code
> Async\AsyncCancellation: ThreadPool task was cancelled before execution
> Async\ThreadPoolException: ThreadPool is closed
> 0 workers, closed: true
