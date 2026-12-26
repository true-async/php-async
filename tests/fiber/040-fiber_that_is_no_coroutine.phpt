--TEST--
A coroutine is not in the Fiber that another one runs, if that Fiber is not a coroutine
--EXTENSIONS--
zend_test
--FILE--
<?php

use function Async\await;
use function Async\spawn;

$test = new _ZendTestFiber(function () {
    $fiber = new Fiber(function () {
        await(spawn(function () {
            var_dump(Fiber::getCurrent());

            try {
                Fiber::suspend();
            } catch (FiberError $error) {
                echo $error->getMessage(), "\n";
            }

            $fiber = new Fiber(function () {
                echo Fiber::suspend(), "\n";
            });
            $fiber->start();
            $fiber->resume('a Fiber in a coroutine');
        }));

        Fiber::suspend();
        echo "end of the Fiber\n";
    });

    _ZendTestFiber::suspend($fiber);
});
$fiber = $test->start();

/* Starts the scheduler */
await(spawn(function () {}));

$fiber->start();
var_dump($fiber->isSuspended(), Fiber::getCurrent());
$fiber->resume();
var_dump($fiber->isTerminated());

?>
--EXPECT--
NULL
Cannot suspend outside of a fiber
a Fiber in a coroutine
bool(true)
NULL
end of the Fiber
bool(true)
