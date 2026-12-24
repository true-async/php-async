--TEST--
Coroutines that need each other's lazy objects, or work for the initializer, do not wait for ever
--FILE--
<?php

use function Async\{await, await_all_or_fail, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

class Service
{
    public $first = 'none';
    public $second = 'none';
}

$class = new ReflectionClass(Service::class);

echo "two objects that need each other\n";
$left = $class->newLazyGhost(function ($object) use (&$right) {
    $object->first = 'left';
    suspend();
    $object->second = $right->first;
});
$right = $class->newLazyGhost(function ($object) use (&$left) {
    $object->first = 'right';
    suspend();
    $object->second = $left->first;
});
$one = spawn(fn () => $left->second);
$two = spawn(fn () => $right->second);
echo outcome($one), ' ', outcome($two), ' ', $left->first, $left->second, ' ', $right->first, $right->second, "\n";

echo "coroutines of the initializer\n";
$object = $class->newLazyGhost(function ($object) {
    await_all_or_fail([
        spawn(function () use ($object) {
            suspend();
            $object->first = 'one';
        }),
        spawn(function () use ($object) {
            $object->second = 'two';
            suspend();
        }),
    ]);
});
$others = [spawn(fn () => $object->first . $object->second), spawn(fn () => $object->first . $object->second)];
echo implode(' ', array_map(outcome(...), $others)), "\n";

echo "a coroutine that completes what the initializer waits for\n";
$object = $class->newLazyGhost(function ($object) {
    $state = new Async\FutureState();
    spawn(function () use ($object, $state) {
        $object->first = 'one';
        $state->complete('two');
    });
    $object->second = await(new Async\Future($state));
});
echo outcome(spawn(fn () => $object->first . $object->second)), "\n";

echo "a recursion and a Fiber\n";
$object = $class->newLazyGhost(function ($object) {
    $object->first = 'one';
    $fiber = new Fiber(function () use ($object) {
        $object->second = $object->first . '+';
        Fiber::suspend();
        $object->second .= $object->first;
    });
    $fiber->start();
    $fiber->resume();
    suspend();
    $object->first = $object->second;
});
echo outcome(spawn(fn () => $object->first . ' ' . $object->second)), "\n";
$gate = new Async\FutureState();
$opened = new Async\Future($gate);
$object = $class->newLazyGhost(function ($object) use ($opened) {
    $object->first = 'half';
    await($opened);
    $object->first = 'done';
});
$busy = spawn(fn () => $object->first);
wait_until_blocked($busy);
$fiber = new Fiber(fn () => $object->first);
$fiber->start();
$gate->complete(null);
echo $fiber->getReturn(), ' ', outcome($busy), "\n";
?>
--EXPECT--
two objects that need each other
'right' 'left' leftright rightleft
coroutines of the initializer
'onetwo' 'onetwo'
a coroutine that completes what the initializer waits for
'onetwo'
a recursion and a Fiber
'one+one one+one'
half 'done'
