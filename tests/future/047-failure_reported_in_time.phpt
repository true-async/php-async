--TEST--
Future: a failure is reported though an await() has timed out before, the source is kept, or the Future was cancelled
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\suspend;
use function Async\timeout;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

$scope = new Scope();
$scope->setExceptionHandler(static function ($scope, $coroutine, Throwable $e): void {
    echo 'scope: ', $e::class, ', ', $e->getMessage(), "\n";
});
await($scope->spawn(static function (): void {
    echo "await() timed out before the callback failed\n";
    $state = new FutureState();
    $job = (new Future($state))->map(static fn() => throw new RuntimeException('after a timeout'));

    try {
        await($job, timeout(1));
    } catch (OperationCanceledException) {
    }

    $state->complete(1);
    settle();
    unset($job);
    settle();

    echo "The source is still in use\n";
    $state = new FutureState();
    $source = new Future($state);
    $source->map(static fn() => throw new RuntimeException('source kept'))->finally(static fn() => null);
    $state->complete(1);
    settle();
    unset($source);

    echo "Cancelled while the callback waits\n";
    $state = new FutureState();
    $mapped = (new Future($state))->map(static function (): void {
        delay(200);
        throw new RuntimeException('nobody listens');
    });
    $state->complete(1);
    settle();
    $mapped->cancel();

    try {
        await($mapped);
    } catch (Async\AsyncCancellation $e) {
        echo $e->getMessage(), "\n";
    }

    delay(1000);
}));
echo "end\n";

?>
--EXPECT--
await() timed out before the callback failed
scope: RuntimeException, after a timeout
The source is still in use
scope: RuntimeException, source kept
Cancelled while the callback waits
Future has been cancelled
scope: RuntimeException, nobody listens
end
