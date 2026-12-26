--TEST--
Scope: a finally() handler gets a scope object also when the script has dropped it before the coroutines have ended
--FILE--
<?php

use Async\Scope;
use function Async\delay;

foreach ([true, false] as $by_cancel) {
    $is_waiting = $is_over = false;
    $scope = new Scope();
    $scope->finally(static function (Scope $scope) use (&$is_over): void {
        var_dump($scope->isCancelled(), $scope->isClosed(), $scope->isFinished());
        $is_over = true;
    });
    $scope->spawn(static function () use (&$is_waiting): void {
        try {
            $is_waiting = true;
            delay(60000);
        } finally {
            delay(10);
            echo "the coroutine ends\n";
        }
    });

    while (!$is_waiting) {
        delay(1);
    }

    if ($by_cancel) {
        $scope->cancel();
    }

    unset($scope);
    echo "dropped\n";

    while (!$is_over) {
        delay(1);
    }
}

?>
--EXPECT--
dropped
the coroutine ends
bool(true)
bool(true)
bool(true)
dropped
the coroutine ends
bool(true)
bool(true)
bool(true)
