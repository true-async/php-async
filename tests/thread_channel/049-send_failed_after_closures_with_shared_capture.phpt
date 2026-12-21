--TEST--
ThreadChannel: a send that fails after copying closures with a shared capture frees each copy once
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;

class Box
{
    public ?Closure $handler = null;

    public function __construct(public array $items)
    {
    }

    public function bound(): Closure
    {
        return function () {
            return $this->items;
        };
    }
}

function target($a, $b)
{
}

$array = [str_repeat('a', 5), [1, 2, $argc]];
$box = new Box($array);
$inner = static fn() => $box;
$cycle = new Box([]);
$cycle->handler = $cycle->bound();

// A refusal inside a WeakMap, whose copy goes on with the other entries.
$keys = [new stdClass, new stdClass, new stdClass, new stdClass];
$map = new WeakMap;
$map[$keys[0]] = static function () { return new class {}; };
$map[$keys[1]] = [$array];
$map[$keys[2]] = str_repeat('b', 24 + $argc);
$map[$keys[3]] = $array;
$bad = STDIN;

$cases = [
    'array' => [static fn() => $array, static fn() => $array, STDIN],
    'object' => [static fn() => $box, static fn() => $box, $box, STDIN],
    'bound object' => [$box->bound(), $box->bound(), STDIN],
    'closure in a closure' => [static fn() => $inner, static fn() => $inner, $inner, STDIN],
    'capture refused halfway' => [static fn() => $box, static fn() => [$box, $array, $bad]],
    'cycle through a closure' => [$cycle->handler, $cycle, STDIN],
    'property' => new Box([$array, STDIN]),
    'weak map' => $map,
    'object, then a closure that is refused' => [$box, static function ($f = target(?, 1)) use ($box) {}],
];

$channel = new ThreadChannel(4);

foreach ($cases as $name => $value) {
    try {
        $channel->send($value);
        echo "$name: sent\n";
    } catch (Throwable $e) {
        echo $name, ': ', strtok($e->getMessage(), ':'), $e->getPrevious() ? ', twice' : '', "\n";
    }
}

// Nothing of a refused message is in the channel.
var_dump($channel->count());

$channel->send([static fn() => $box, static fn() => $box]);
[$first, $second] = $channel->recv();
var_dump($first() === $second(), $first()->items === $array);
echo "Done\n";
?>
--EXPECT--
array: Cannot transfer a resource between threads
object: Cannot transfer a resource between threads
bound object: Cannot transfer a resource between threads
closure in a closure: Cannot transfer a resource between threads
capture refused halfway: Cannot transfer a resource between threads
cycle through a closure: Cannot transfer a resource between threads
property: Cannot transfer a resource between threads
weak map: Cannot transfer closure to another thread
object, then a closure that is refused: Cannot transfer closure to another thread
int(0)
bool(true)
bool(true)
Done
