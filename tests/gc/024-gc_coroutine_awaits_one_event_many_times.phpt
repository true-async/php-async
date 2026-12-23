--TEST--
GC: a coroutine that waits for one event many times is collected around, not through
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\await_all;
use function Async\delay;
use function Async\spawn;

foreach ([1, 2, 16, 48] as $times) {
    $state = new FutureState();
    $future = new Future($state);
    $waiter = spawn(static fn() => await_all(array_fill(0, $times, $future)));
    delay(1);

    // Garbage that refers to the waiting coroutine makes the collector visit it.
    $ring = new stdClass();
    $ring->self = $ring;
    $ring->waiter = $waiter;
    unset($ring);
    gc_collect_cycles();
    // The collector may run in a coroutine of its own.
    delay(1);

    $state->complete('value');
    [$results] = await($waiter);
    echo $times, ': ', count($results), "\n";
}

?>
--EXPECT--
1: 1
2: 2
16: 16
48: 48
