--TEST--
RemoteFuture: a FutureState that the other thread drops without completing it rejects the Future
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
use function Async\spawn_thread;

function show(string $name, Future $future): void
{
    try {
        await($future);
        echo "$name: completed\n";
    } catch (Throwable $e) {
        echo "$name: ", get_class($e), ': ', $e->getMessage(), "\n";
    }
}

function start(bool $fails): array
{
    $state = new FutureState();

    return [new Future($state), spawn_thread(static function () use ($state, $fails): void {
        if ($fails) {
            throw new RuntimeException('thread failed');
        }
    })];
}

[$future, $thread] = start(false);
show('returned', $future);
await($thread);

[$future, $thread] = start(true);
show('failed', $future);

try {
    await($thread);
} catch (Throwable $e) {
    echo "thread reported\n";
}

$pool = new ThreadPool(1);
$state = new FutureState();
$future = new Future($state);
$pool->submit(static function (FutureState $state): void {
}, $state)->ignore();
$pool->cancel();
show('task of a cancelled pool', $future);

// Sent, but not received: the script ends, nobody awaits the Future.
$channel = new ThreadChannel(1);
$state = new FutureState();
$pending = (new Future($state))->ignore();
$channel->send($state);

[$left, $thread] = start(false);
$left->ignore();
await($thread);
echo "end\n";

?>
--EXPECT--
returned: Async\AsyncException: The FutureState given to another thread was dropped without being completed
failed: Async\AsyncException: The FutureState given to another thread was dropped without being completed
thread reported
task of a cancelled pool: Async\AsyncException: The FutureState given to another thread was dropped without being completed
end
