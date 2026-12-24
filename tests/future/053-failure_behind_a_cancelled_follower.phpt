--TEST--
Future: a failure is reported when the only Future made from it was cancelled
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
        suspend();
    }
}

$state = new FutureState();
$failed = (new Future($state))->map(static fn() => throw new RuntimeException('payment failed'));
$failed->map(static fn() => null)->ignore()->cancel();
$state->complete(1);
settle();
unset($failed);
echo "end\n";

?>
--EXPECTF--
Warning: Unhandled exception in Future: payment failed; %a
end
