--TEST--
A coroutine that waits in a fiber of another extension goes on in that fiber
--EXTENSIONS--
zend_test
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

function lines(string $name): array {
    $lines = [];
    $test = new _ZendTestFiber(function () use ($name, &$lines) {
        delay(1);
        $lines[] = _ZendTestFiber::suspend("$name: out of the fiber");

        /* Not a coroutine here: it switches fibers itself. */
        $fiber = new Fiber(function () use ($name) {
            suspend();
            $value = Fiber::suspend("$name: out of the Fiber");
            delay(1);
            return $value;
        });
        $lines[] = $fiber->start();
        suspend();
        $fiber->resume("$name: into the Fiber");
        $lines[] = $fiber->getReturn();
    });

    $lines[] = $test->start();
    suspend();
    $test->resume("$name: into the fiber");
    $lines[] = "$name: end";

    return $lines;
}

/* Runs whenever the others wait */
$ticker = spawn(function () {
    while (true) {
        suspend();
    }
});

/* The main script waits in one as well. */
print_r(lines('main'));
print_r(await(spawn(lines(...), 'coroutine')));

echo "exception and cancellation\n";

try {
    await(spawn(function () {
        $test = new _ZendTestFiber(function () {
            delay(1);
            throw new Exception('from the fiber');
        });
        $test->start();
    }));
} catch (Exception $exception) {
    echo $exception->getMessage(), "\n";
}

$is_waiting = false;
$coroutine = spawn(function () use (&$is_waiting) {
    $test = new _ZendTestFiber(function () use (&$is_waiting) {
        try {
            $is_waiting = true;
            delay(60000);
        } finally {
            delay(1);
            echo "end of the fiber\n";
        }
    });

    try {
        $test->start();
    } finally {
        echo "end of the coroutine\n";
    }
});
/* The time of one delay() can be over before the coroutine had its turn */
while (!$is_waiting) {
    delay(1);
}
$coroutine->cancel();

try {
    await($coroutine);
} catch (Async\AsyncCancellation) {
    echo "cancelled\n";
}

$ticker->cancel();

?>
--EXPECT--
Array
(
    [0] => main: out of the fiber
    [1] => main: into the fiber
    [2] => main: out of the Fiber
    [3] => main: into the Fiber
    [4] => main: end
)
Array
(
    [0] => coroutine: out of the fiber
    [1] => coroutine: into the fiber
    [2] => coroutine: out of the Fiber
    [3] => coroutine: into the Fiber
    [4] => coroutine: end
)
exception and cancellation
from the fiber
end of the fiber
end of the coroutine
cancelled
