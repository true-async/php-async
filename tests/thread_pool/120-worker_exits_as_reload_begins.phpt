--TEST--
ThreadPool: reload() does not wait for a worker that ends while the rotation begins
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

const WORKERS = 6;

$pool = new ThreadPool(WORKERS + 1, WORKERS + 1);

// The first channel reload() makes drops these, which takes long enough for workers to end meanwhile.
$rows = [];
for ($i = 0; $i < 10000; $i++) {
    $rows[] = [$i, "row $i"];
}

$unused = [];
for ($i = 0; $i < 63; $i++) {
    $unused[] = $channel = new ThreadChannel(1);
    $channel->send($rows);
}
unset($channel);

for ($i = 0; $i < WORKERS; $i++) {
    $pool->submit(static function (int $microseconds): void {
        usleep($microseconds);
        exit(0);
    }, 100_000 + $i * 5_000);
}

delay(100);
$unused = null;

$reload = spawn(static function () use ($pool): string {
    $pool->reload();

    return 'reloaded';
});
$watch = spawn(static function () use ($reload): void {
    delay(10000);
    echo "reload() still waits\n";
    $reload->cancel();
});

echo await($reload), "\n";
$watch->cancel();
$pool->close();
?>
--EXPECT--
reloaded
