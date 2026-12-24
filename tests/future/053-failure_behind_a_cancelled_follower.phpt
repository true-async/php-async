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
end

Fatal error: Uncaught RuntimeException: payment failed in %s053-failure_behind_a_cancelled_follower.php:15
Stack trace:
#0 [internal function]: {closure:%s}(1)
#1 {main}
  thrown in %s on line 15
