--TEST--
ThreadPool: a worker still busy after a cancelled reload() keeps its channel when the next reload() replaces it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$pool = new ThreadPool(2, 4);

$busy = static function (): string {
    usleep(1200000);
    return 'task done';
};
$tasks = [$pool->submit($busy), $pool->submit($busy)];
delay(100);

$reload = static function () use ($pool): void {
    try {
        $pool->reload();
    } catch (AsyncCancellation) {
        echo "reload cancelled\n";
    }
};

$first = spawn($reload);
delay(100);
$first->cancel();
delay(50);

// It does not wait for the workers the first one left busy.
await(spawn($reload));
echo "second reload is over, ", $pool->getRunningCount(), " tasks still run\n";

// Enough channels for the thread to drop the ones only it still knows.
for ($i = 0; $i < 300; $i++) {
    new ThreadChannel(1);
}

foreach ($tasks as $task) {
    echo await($task), "\n";
}

// The busy workers now return to their channel.
delay(300);
$pool->close();
echo "end\n";
?>
--EXPECT--
reload cancelled
second reload is over, 2 tasks still run
task done
task done
end
