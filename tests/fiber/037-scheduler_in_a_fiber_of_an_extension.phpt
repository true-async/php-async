--TEST--
The scheduler does not start in a fiber that another extension has made
--EXTENSIONS--
zend_test
--FILE--
<?php

$fiber = new _ZendTestFiber(function () {
    try {
        Async\spawn(function () {
            echo "never\n";
        });
    } catch (Async\AsyncException $exception) {
        echo $exception->getMessage(), "\n";
    }

    echo "end of the fiber\n";
    return true;
});

$fiber->start();

/* The main script may start it. */
Async\await(Async\spawn(function () {
    echo "coroutine\n";
}));

echo "end of the script\n";

?>
--EXPECT--
The True Async Scheduler cannot be started from within a Fiber
end of the fiber
coroutine
end of the script
