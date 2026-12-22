--TEST--
Scope: a coroutine in awaitAfterCancellation() is cancelled in the tick in which the last coroutine of the scope ends
--FILE--
<?php
/*
 * The awaiter gives back its reference to the scope while the scope notifies it of its end.
 */
use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

foreach ([1, 2] as $cancels) {
    $state = new FutureState();
    $future = new Future($state);
    $scope = new Scope();
    $awaiter = spawn(static function () use ($scope, $cancels): void {
        suspend();
        suspend();
        while ($cancels-- > 0) {
            $scope->cancel();
        }
        $scope->awaitAfterCancellation();
        echo "not reached\n";
    });
    $scope->spawn(static function () use ($future): void {
        try {
            delay(5000);
        } finally {
            await($future);
            echo "cleanup is over\n";
        }
    });
    unset($scope);
    delay(5);
    spawn(static function () use ($awaiter, $state): void {
        $state->complete(1);
        $awaiter->cancel();
    });
    delay(5);
    unset($awaiter);
}
echo "end\n";
?>
--EXPECT--
cleanup is over
cleanup is over
end
