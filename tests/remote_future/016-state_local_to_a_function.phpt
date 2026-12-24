--TEST--
RemoteFuture: the thread completes the Future when the caller has dropped the FutureState
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\spawn_thread;

function start(): array
{
    $state = new FutureState();
    $future = new Future($state);

    return [$future, spawn_thread(static function () use ($state): void {
        usleep(20000);
        $state->complete('from the thread');
    })];
}

[$future, $thread] = start();
echo await($future), "\n";
await($thread);
echo "end\n";

?>
--EXPECT--
from the thread
end
