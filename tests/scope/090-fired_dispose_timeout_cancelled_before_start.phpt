--TEST--
Scope::disposeAfterTimeout(): the coroutine of a fired timer that is cancelled before it starts lets the scope go
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\get_coroutines;
use function Async\spawn;
use function Async\suspend;

/* Holds the thread, so that every timer due meanwhile fires in one tick. */
function block(int $ms): void
{
    $end = hrtime(true) + $ms * 1000000;
    while (hrtime(true) < $end);
}

$scope = new Scope();
$scope->finally(static function (): void { echo "finally of the scope\n"; });
$worker = $scope->spawn(static function (): void { delay(300); echo "worker ends\n"; });

spawn(static function () use ($worker): void {
    $known = get_coroutines();
    delay(20);

    foreach (get_coroutines() as $coroutine) {
        if (false == in_array($coroutine, $known, true)) {
            echo "timer coroutine started: ";
            var_dump($coroutine->isStarted());
            $coroutine->cancel();
        }
    }
});
suspend();
$scope->disposeAfterTimeout(20);
block(40);
delay(20);
echo "worker cancelled: ";
var_dump($worker->isCancelled());
await($worker);
unset($scope);
echo "end\n";
?>
--EXPECT--
timer coroutine started: bool(false)
worker cancelled: bool(false)
worker ends
end
finally of the scope
