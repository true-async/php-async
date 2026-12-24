--TEST--
RemoteFuture: a chain on a transferred FutureState is neither collected nor forgotten while the thread works
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\await_any_or_fail;
use function Async\delay;
use function Async\spawn_thread;
use function Async\suspend;

function start(): Future
{
    $state = new FutureState();
    $future = new Future($state);
    spawn_thread(static function () use ($state): void {
        usleep(30000);
        $state->complete('value');
    });

    return $future;
}

$mapped = start()->map(strtoupper(...));
gc_collect_cycles();
echo 'after a collection: ', await($mapped), "\n";

$future = start();
$mapped = $future->map(strtoupper(...));
await_any_or_fail([$future, Future::completed(1)]);
echo 'beside an await function: ', await($mapped), "\n";

$future = start();

while (!$future->isCompleted()) {
    suspend();
}

echo 'polled: ', await($future), "\n";

$channel = new ThreadChannel(1);
$state = new FutureState();
$future = new Future($state);
$channel->send($state);
unset($channel, $state);

try {
    await($future);
} catch (Async\AsyncException $e) {
    echo 'lost with its channel: ', $e->getMessage(), "\n";
}

$pool = new ThreadPool(1);
$task = $pool->submit(static fn() => 1);
$kept = [$task->map(static fn($value) => $value)->ignore(), $task->map(static fn($value) => $value)->ignore()];
delay(50);
$pool->close();
echo "end\n";

?>
--EXPECT--
after a collection: VALUE
beside an await function: VALUE
polled: value
lost with its channel: The FutureState given to another thread was dropped without being completed
end
