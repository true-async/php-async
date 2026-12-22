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

// Workers of an earlier pool may still boot, so every pool reads a file of its own.
$files = [];
$start = static function (string $code) use (&$files): array {
    $files[] = $file = sys_get_temp_dir() . '/tp_reload_slow_' . getmypid() . '_' . count($files);
    $booted = new ThreadChannel(8);
    $pool = new ThreadPool(2, 4, static function () use ($file, $booted): void {
        $code = @file_get_contents($file);

        if ($code === false) {
            $booted->send(true);
            return;
        }

        usleep(300_000);

        if ($code === 'bad') {
            throw new RuntimeException('bad code');
        }
    });
    $booted->recv();
    $booted->recv();
    file_put_contents($file, $code);

    return [$pool, spawn(static function () use ($pool): string {
        try {
            $pool->reload();

            return 'reloaded';
        } catch (Throwable $e) {
            return get_class($e) . ': ' . $e->getMessage();
        }
    })];
};

// A thread leaves the count a moment after its last task.
$workers = static function (ThreadPool $pool, int $expected): int {
    for ($i = 0; $i < 500 && $pool->getWorkerCount() !== $expected; $i++) {
        delay(10);
    }

    return $pool->getWorkerCount();
};

$answer = static function (callable $wait): string {
    try {
        return (string) $wait();
    } catch (Throwable $e) {
        return get_class($e) . ': ' . $e->getMessage();
    }
};

echo "-- cancelled\n";
[$pool, $reload] = $start('good');
delay(100);
$reload->cancel();
echo strtok($answer(static fn() => await($reload)), ':'), "\n";
echo await($pool->submit(static fn() => 'old workers serve')), "\n";
$pool->reload();
echo await($pool->submit(static fn() => 'new workers serve')), ', ';
echo $workers($pool, 2), " workers\n";
$pool->close();

echo "-- closed\n";
[$pool, $reload] = $start('good');
delay(100);
$pool->close();
echo await($reload), "\n";
echo $workers($pool, 0), " workers\n";

$leave = static function (ThreadPool $pool): array {
    $exits = [];

    for ($i = 0; $i < 2; $i++) {
        $exits[] = $pool->submit(static function (): void {
            usleep(100_000);
            exit(0);
        });
    }

    $left = $pool->submit(static fn() => 'served');

    return [$exits, $left];
};

foreach (['good', 'bad'] as $code) {
    echo "-- every worker exits, $code code\n";
    [$pool, $reload] = $start($code);
    delay(50);
    [$exits, $left] = $leave($pool);

    foreach ($exits as $exit) {
        echo $answer(static fn() => await($exit)), "\n";
    }

    echo await($reload), "\n";
    echo $answer(static fn() => await($left)), "\n";
    echo $answer(static fn() => await($pool->submit(static fn() => 'served'))), "\n";
    echo $workers($pool, $code === 'good' ? 2 : 0), ' workers, closed: ', var_export($pool->isClosed(), true), "\n";
    $pool->close();
}

array_map(unlink(...), $files);
?>
--EXPECT--
-- cancelled
Async\AsyncCancellation
old workers serve
new workers serve, 2 workers
-- closed
reloaded
0 workers
-- every worker exits, good code
Async\ThreadTransferException: ThreadPool worker terminated via exit()
Async\ThreadTransferException: ThreadPool worker terminated via exit()
reloaded
Async\AsyncCancellation: ThreadPool task was cancelled before execution
served
2 workers, closed: false
-- every worker exits, bad code
Async\ThreadTransferException: ThreadPool worker terminated via exit()
Async\ThreadTransferException: ThreadPool worker terminated via exit()
RuntimeException: bad code
Async\AsyncCancellation: ThreadPool task was cancelled before execution
Async\ThreadPoolException: ThreadPool is closed
0 workers, closed: true
