--TEST--
A zombie coroutine that catches its cancellation and waits again is terminated after async.shutdown_grace
--INI--
async.shutdown_grace=100
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

$scope = (new Scope())->allowZombies();
$zombie = $scope->spawn(function () {
    while (true) {
        try {
            delay(10000);
        } catch (\Throwable $e) {
            echo $e->getMessage(), "\n";
        }
    }
});

while (!$zombie->isStarted()) {
    suspend();
}

$scope->dispose();
echo "main ends\n";
?>
--EXPECTF--
main ends
Zombie coroutine cancelled: no active coroutines are left
%AWarning: 1 zombie coroutine(s) did not end within async.shutdown_grace after the final cancellation and are terminated in %s
in time: yes
