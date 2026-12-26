--TEST--
The scheduler that gets no stack does not start: whoever has asked for it gets the exception, and may ask again
--INI--
fiber.stack_size=1K
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$fiber = new Fiber(function () {
    echo "never\n";
});

$calls = [
    'spawn' => fn() => spawn(fn() => 1),
    'suspend' => fn() => suspend(),
    'delay' => fn() => delay(1),
    'Scope' => fn() => (new Async\Scope)->spawn(fn() => 1),
    'TaskGroup' => fn() => (new Async\TaskGroup)->spawn(fn() => 1),
    'Channel' => fn() => (new Async\Channel(1))->recv(),
    'Fiber' => fn() => $fiber->start(),
];

foreach ($calls as $name => $call) {
    try {
        $call();
        echo "$name: no exception\n";
    } catch (Exception $exception) {
        echo $name, ': ', get_class($exception), ': ', $exception->getMessage(), "\n";
    }
}

ini_set('fiber.stack_size', '1M');
var_dump(await(spawn(function () {
    delay(1);
    return 'coroutine';
})));

$fiber = new Fiber(function () {
    var_dump(Fiber::suspend());
});
$fiber->start();
$fiber->resume('fiber');

?>
--EXPECTF--
spawn: Exception: Fiber stack size is too small, it needs to be at least %d bytes
suspend: Exception: Fiber stack size is too small, it needs to be at least %d bytes
delay: Exception: Fiber stack size is too small, it needs to be at least %d bytes
Scope: Exception: Fiber stack size is too small, it needs to be at least %d bytes
TaskGroup: Exception: Fiber stack size is too small, it needs to be at least %d bytes
Channel: Exception: Fiber stack size is too small, it needs to be at least %d bytes
Fiber: Exception: Fiber stack size is too small, it needs to be at least %d bytes
string(9) "coroutine"
string(5) "fiber"
