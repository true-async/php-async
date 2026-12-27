--TEST--
A coroutine that gets no stack fails with an exception, the others go on
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

class Argument
{
    public function __destruct()
    {
        try {
            delay(1);
            echo "never\n";
        } catch (Async\AsyncException $exception) {
            echo 'destructor: ', $exception->getMessage(), "\n";
        }
    }
}

function report(callable $call): void {
    try {
        $call();
        echo "no exception\n";
    } catch (Exception $exception) {
        echo get_class($exception), ': ', $exception->getMessage(),
            ' in line ', $exception->getLine(), "\n";
    }
}

/* They hold every fiber of the pool. */
$gate = new Async\FutureState;
$future = new Async\Future($gate);
$others = [];

for ($i = 0; $i < 6; $i++) {
    $others[] = spawn(function () use ($i, $future) {
        await($future);
        return $i;
    });
}

suspend();
ini_set('fiber.stack_size', '1K');

$coroutine = spawn(fn($argument) => 'never', new Argument);
report(fn() => await($coroutine));
var_dump($coroutine->isCompleted(), $coroutine->isCancelled());

$fiber = new Fiber(fn() => 'never');
report(fn() => $fiber->start());
var_dump($fiber->isTerminated());

$scope = new Async\Scope;
$scope->setExceptionHandler(function ($scope, $coroutine, $exception) {
    echo 'handler: ', $exception->getMessage(), "\n";
});
$scope->spawn(fn() => 'never');
delay(1);

$coroutine = spawn(fn() => 'never');
$coroutine->cancel();

try {
    await($coroutine);
} catch (Async\AsyncCancellation) {
    echo "cancelled\n";
}

$gate->complete(null);

foreach ($others as $other) {
    echo await($other), "\n";
}

/* A fiber is free again. */
var_dump(await(spawn(fn() => 'coroutine')));

?>
--EXPECTF--
destructor: The coroutine cannot wait: no fiber could be made for it
Exception: Fiber stack size is too small, it needs to be at least %d bytes in line 46
bool(true)
bool(false)
Exception: Fiber stack size is too small, it needs to be at least %d bytes in line 51
bool(true)
handler: Fiber stack size is too small, it needs to be at least %d bytes
cancelled
0
1
2
3
4
5
string(9) "coroutine"
