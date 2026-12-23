--TEST--
Fiber that was never started and whose coroutine is cancelled can be dropped, kept or awaited
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\suspend;

// Enough turns for a cancelled coroutine and its finally handlers to end.
function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
        suspend();
    }
}

$body = static function (): void {
    echo "must not run\n";
};

echo "Scope cancelled, the fiber dropped in the same coroutine\n";
$scope = new Scope();
$scope->spawn(static function () use ($body): void {
    $fiber = new Fiber($body);

    try {
        delay(1000);
    } catch (AsyncCancellation $e) {
        echo $e->getMessage(), "\n";
    }
});
settle();
$scope->cancel();
settle();

echo "Dropped before the scheduler ends the coroutine\n";
$fiber = new Fiber($body);
$fiber->getCoroutine()->finally(static function (): void {
    echo "finally\n";
});
$fiber->getCoroutine()->cancel();
unset($fiber);
settle();

echo "Dropped after it\n";
$fiber = new Fiber($body);
$fiber->getCoroutine()->cancel();
settle();
var_dump($fiber->getCoroutine()->isCompleted());
unset($fiber);

echo "Dropped by the finally handler\n";
$fiber = new Fiber($body);
$fiber->getCoroutine()->finally(static function () use (&$fiber): void {
    $fiber = null;
    echo "finally\n";
});
$fiber->getCoroutine()->cancel();
settle();

echo "The coroutine outlives the fiber\n";
$fiber = new Fiber($body);
$coroutine = $fiber->getCoroutine();
unset($fiber);
$coroutine->cancel();

try {
    await($coroutine);
} catch (AsyncCancellation $e) {
    echo $e->getMessage(), "\n";
}

unset($coroutine);

echo "End\n";
?>
--EXPECT--
Scope cancelled, the fiber dropped in the same coroutine
Scope was cancelled
Dropped before the scheduler ends the coroutine
finally
Dropped after it
bool(true)
Dropped by the finally handler
finally
The coroutine outlives the fiber
Coroutine cancelled
End
