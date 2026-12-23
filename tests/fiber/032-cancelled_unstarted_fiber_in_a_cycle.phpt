--TEST--
Fiber that was never started, its coroutine cancelled, in a reference cycle: the garbage collector frees both
--FILE--
<?php

use function Async\suspend;

function cycle(): void
{
    $holder = new stdClass();
    $holder->self = $holder;
    $holder->fiber = new Fiber(static function (): void {});
    $holder->fiber->getCoroutine()->cancel();
    suspend();
    unset($holder);
    gc_collect_cycles();
}

for ($i = 0; $i < 50; $i++) {
    cycle();
}

$before = memory_get_usage();

for ($i = 0; $i < 200; $i++) {
    cycle();
}

var_dump(memory_get_usage() - $before < 20_000);
?>
--EXPECT--
bool(true)
