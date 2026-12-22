--TEST--
Scope::disposeAfterTimeout() cancels the scope although the main script ended before the timer fired
--FILE--
<?php

use Async\Scope;
use function Async\delay;

$start = hrtime(true);

register_shutdown_function(function () use ($start) {
    echo "in time: ", (hrtime(true) - $start) / 1e9 < 5 ? "yes" : "no", "\n";
});

$scope = new Scope();
$scope->spawn(function () {
    try {
        delay(10000);
        echo "slept\n";
    } catch (\Async\AsyncCancellation $e) {
        echo $e->getMessage(), "\n";
    }
});
$scope->disposeAfterTimeout(50);

echo "main ends\n";
?>
--EXPECT--
main ends
Scope has been disposed due to timeout
in time: yes
