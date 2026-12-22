--TEST--
ThreadPool: a FutureState passed to a task that never runs is released with it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!is_readable('/proc/self/statm')) die('skip needs /proc/self/statm');
if (getenv('USE_ZEND_ALLOC') === '0') die('skip freed memory is kept by the allocator under test');
?>
--FILE--
<?php

use Async\FutureState;
use Async\ThreadPool;
use function Async\await;

function kilobytes(): int
{
    return (int) explode(' ', file_get_contents('/proc/self/statm'))[1] * 4;
}

$round = static function (): void {
    $pool = new ThreadPool(1, 1000);
    $pool->submit(static function (): void { usleep(20000); });
    $tasks = [];

    for ($i = 0; $i < 900; $i++) {
        $tasks[] = $pool->submit(static fn(FutureState $state) => $state->complete(1), new FutureState());
    }

    $pool->cancel();

    foreach ($tasks as $task) {
        try {
            await($task);
        } catch (Async\AsyncCancellation) {
        }
    }
};

for ($i = 0; $i < 10; $i++) {
    $round();
}

$before = kilobytes();

for ($i = 0; $i < 40; $i++) {
    $round();
}

$grown = kilobytes() - $before;
echo $grown < 2000 ? 'released' : "grown by $grown KB", "\n";
?>
--EXPECT--
released
