--TEST--
fiber.stack_size that a script changes holds for the next fibers and coroutines, whichever fibers are free
--SKIPIF--
<?php
if (ini_get('zend.max_allowed_stack_size') === false) die('skip no stack limit support');
?>
--FILE--
<?php

use function Async\await;
use function Async\spawn;
use function Async\suspend;

class Recursion
{
    public function __destruct()
    {
        new Recursion;
    }
}

function depth(): int {
    try {
        new Recursion;
    } catch (Error $error) {
        return count($error->getTrace());
    }
}

function depths(string $stack_size): array {
    ini_set('fiber.stack_size', $stack_size);
    $coroutines = [];

    for ($i = 0; $i < 12; $i++) {
        $coroutines[] = spawn(function () use ($i) {
            if ($i % 3 === 0) {
                suspend();
            }

            if ($i % 4 === 0) {
                $fiber = new Fiber(depth(...));
                $fiber->start();
                return $fiber->getReturn();
            }

            return depth();
        });
    }

    return array_map(await(...), $coroutines);
}

$first = depths('1M');
$small = depths('512K');
$big = depths('2M');

var_dump(max($small) < min($first), max($first) < min($big));

/* No stack can be so small: the free fibers keep theirs. */
ini_set('fiber.stack_size', '1K');
var_dump(await(spawn(fn() => 'done')));

?>
--EXPECT--
bool(true)
bool(true)
string(4) "done"
