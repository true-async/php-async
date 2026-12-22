--TEST--
A zombie coroutine that holds a suspended fiber is cancelled once no active coroutine is left
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 4 ? "yes" : "no", "\n";
});

$scope = (new Scope())->allowZombies();
$fiberStarted = false;
$scope->spawn(function () use (&$fiberStarted) {
    $fiber = new Fiber(function () {
        try {
            Fiber::suspend();
        } finally {
            echo "fiber unwound\n";
        }
    });
    $fiber->start();
    $fiberStarted = true;

    try {
        delay(10000);
    } finally {
        echo "zombie unwound\n";
    }
});

while (!$fiberStarted) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECT--
main ends
zombie unwound
fiber unwound
in time: yes
