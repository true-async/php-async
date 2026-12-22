--TEST--
Scope: the scope of a cancelled iterate() goes with its last coroutine and does not hold its parent
--FILE--
<?php

use Async\Scope;
use function Async\current_coroutine;
use function Async\delay;
use function Async\iterate;
use function Async\suspend;

foreach ([false, true] as $with_handler) {
    $scope = new Scope();
    $scope->finally(static function (): void {
        echo "finally of the scope\n";
    });
    $scope->spawn(static function () use ($with_handler): void {
        iterate([1], static function () use ($with_handler): void {
            $with_handler && current_coroutine()->finally(static function (): void {
                echo "finally of the item\n";
            });

            try {
                delay(5000);
            } finally {
                delay(5);
            }
        });
    });
    suspend();
    suspend();
    $scope->cancel();
    delay(30);
    echo "--\n";
}
?>
--EXPECT--
finally of the scope
--
finally of the item
finally of the scope
--
