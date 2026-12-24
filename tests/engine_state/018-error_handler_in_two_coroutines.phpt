--TEST--
An error handler that waits is called for the errors of other coroutines too
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

function handler(int $type, string $message): bool
{
    echo "begins: $message\n";
    suspend();
    echo "ends: $message\n";

    return true;
}

set_error_handler(handler(...));

$first = spawn(function () {
    trigger_error('first');
    trigger_error('third');
});
$second = spawn(fn () => trigger_error('second'));
await($first);
await($second);

echo "an error in the handler goes the standard way\n";
set_error_handler(function (int $type, string $message) {
    suspend();
    echo $undefined;
    suspend();
    echo "handled: $message\n";
});
$coroutines = [spawn(fn () => trigger_error('one')), spawn(fn () => trigger_error('two'))];
array_map(await(...), $coroutines);

echo "\nanother coroutine changes the handler meanwhile\n";
$gate = new Async\FutureState();
$opened = new Async\Future($gate);
set_error_handler(function (int $type, string $message) use ($opened) {
    echo "old: $message\n";
    await($opened);
    echo "old ends: $message\n";
});
$first = spawn(fn () => trigger_error('one'));
wait_until_blocked($first);
restore_error_handler();
set_error_handler(fn (int $type, string $message) => print("new: $message\n"));
trigger_error('two');
$gate->complete(null);
await($first);
trigger_error('three');

echo "the handler sets another one for itself\n";
set_error_handler(function (int $type, string $message) {
    set_error_handler(fn (int $type, string $message) => print("inner: $message\n"));
    suspend();
    trigger_error('inside');
    echo "outer: $message\n";
});
await(spawn(fn () => trigger_error('one')));
trigger_error('two');

echo "an exception of the handler\n";
set_error_handler(function (int $type, string $message) {
    suspend();
    throw new ErrorException($message);
});
$coroutines = [spawn(fn () => trigger_error('one')), spawn(fn () => trigger_error('two'))];
echo implode(', ', array_map(outcome(...), $coroutines)), "\n";
?>
--EXPECTF--
begins: first
begins: second
ends: first
begins: third
ends: second
ends: third
an error in the handler goes the standard way

Warning: Undefined variable $undefined in %s on line %d

Warning: Undefined variable $undefined in %s on line %d
handled: one
handled: two

another coroutine changes the handler meanwhile
old: one
new: two
old ends: one
new: three
the handler sets another one for itself
inner: inside
outer: one
inner: two
an exception of the handler
ErrorException: one, ErrorException: two
