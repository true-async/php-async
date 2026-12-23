--TEST--
Future: a failure is reported though an await() has timed out before, the source is kept, or the Future was cancelled
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use function Async\await;
use function Async\delay;
use function Async\suspend;
use function Async\timeout;

function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
        suspend();
    }
}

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

echo "The source is still in use\n";
$state = new FutureState();
$source = new Future($state);
$source->map(static fn() => throw new RuntimeException('source kept'))->finally(static fn() => null);
$state->complete(1);
settle();

echo "Cancelled while the callback waits\n";
$state = new FutureState();
$mapped = (new Future($state))->map(static function (): void {
    delay(5);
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

delay(20);
echo "end\n";

?>
--EXPECTF--
await() timed out before the callback failed

Warning: Unhandled exception in Future: after a timeout; %a
The source is still in use

Warning: Future was never used; %a

Warning: Unhandled exception in Future: source kept; %a
Cancelled while the callback waits
Future has been cancelled

Warning: Unhandled exception in Future: nobody listens; %a
end
