--TEST--
ThreadPool: exit() in the only new worker while reload() waits for the old ones does not close the pool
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
use function Async\timeout;

foreach ([null, static function (): void {}] as $bootloader) {
    $gate = new ThreadChannel(2);
    $pool = new ThreadPool(2, 8, $bootloader);
    $old = [];

    for ($i = 0; $i < 2; $i++) {
        $old[] = $pool->submit(static fn() => $gate->recv());
    }

    while ($pool->getRunningCount() < 2) {
        delay(10);
    }

    $reload = spawn(static fn() => $pool->reload());

    // Three threads: the first new worker is there.
    while ($pool->getWorkerCount() < 3) {
        delay(10);
    }

    // Tasks reach it as soon as the old workers are told to leave.
    do {
        $probe = $pool->submit(static fn() => true);

        try {
            $reached = await($probe, timeout(200));
        } catch (Throwable) {
            $reached = false;
        }
    } while (!$reached);

    try {
        await($pool->submit(static function (): void { exit(0); }));
    } catch (Async\ThreadTransferException $e) {
        echo $e->getMessage(), "\n";
    }

    while ($pool->getWorkerCount() > 2) {
        delay(10);
    }

    $left = $pool->submit(static fn() => 'served');
    $gate->send('old task done');
    $gate->send('old task done');
    echo await($old[0]), ', ', await($old[1]), "\n";
    echo await($left), "\n";
    await($reload);

    for ($i = 0; $i < 500 && $pool->getWorkerCount() !== 2; $i++) {
        delay(10);
    }

    echo $pool->getWorkerCount(), ' workers, closed: ', var_export($pool->isClosed(), true), "\n";
    $pool->close();
}
?>
--EXPECT--
ThreadPool worker terminated via exit()
old task done, old task done
served
2 workers, closed: false
ThreadPool worker terminated via exit()
old task done, old task done
served
2 workers, closed: false
