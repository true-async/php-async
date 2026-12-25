--TEST--
An initializer of a lazy object that throws or is cancelled: the next coroutine calls it again
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

#[AllowDynamicProperties]
class Service
{
    public $host;
}

$class = new ReflectionClass(Service::class);
$calls = 0;
$fails = 1;

$initialize = function ($object) use (&$calls, &$fails) {
    $calls++;
    $object->host = "half $calls";
    $object->dynamic = $calls;
    suspend();

    if ($fails > 0) {
        $fails--;
        throw new Exception("refused $calls");
    }

    $object->host = "db $calls";
};
$ghost = fn () => $class->newLazyGhost($initialize);
$proxy = fn () => $class->newLazyProxy(function ($object) use ($initialize) {
    $initialize($real = new Service());

    return $real;
});

foreach (['ghost' => $ghost, 'proxy' => $proxy] as $kind => $make) {
    echo "$kind\n";
    $calls = 0;
    $fails = 1;
    $object = $make();
    $coroutines = [];

    for ($i = 0; $i < 3; $i++) {
        $coroutines[] = spawn(fn () => "$object->host $object->dynamic");
    }

    echo implode(', ', array_map(outcome(...), $coroutines)), " | $calls calls\n";

    $calls = 0;
    $object = $make();
    $first = spawn(fn () => $object->host);
    $second = spawn(fn () => $object->host);
    $third = spawn(fn () => $object->host);
    wait_until_blocked($second, $third);
    var_dump($class->isUninitializedLazyObject($object));
    $second->cancel(new Async\AsyncCancellation('stop'));
    $first->cancel(new Async\AsyncCancellation('stop'));
    echo implode(', ', array_map(outcome(...), [$first, $second, $third])), " | $calls calls\n";
}

echo "the last reference goes while others wait\n";
$object = $ghost();
$first = spawn(fn () => $object->host);
$second = spawn(fn () => $object->host);
wait_until_blocked($first, $second);
unset($object);
echo outcome($first), ' ', outcome($second), "\n";
?>
--EXPECT--
ghost
Exception: refused 1, 'db 2 2', 'db 2 2' | 2 calls
bool(true)
Async\AsyncCancellation: stop, Async\AsyncCancellation: stop, 'db 2' | 2 calls
proxy
Exception: refused 1, 'db 2 2', 'db 2 2' | 2 calls
bool(true)
Async\AsyncCancellation: stop, Async\AsyncCancellation: stop, 'db 2' | 2 calls
the last reference goes while others wait
'db 3' 'db 3'
