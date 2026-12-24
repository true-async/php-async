--TEST--
Future: no warning about a Future that an await function did not need
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use function Async\await;
use function Async\await_first_success;
use function Async\delay;
use function Async\timeout;

function race(): array
{
    $winner = new FutureState();
    $loser = new FutureState();
    $futures = [new Future($winner), new Future($loser)];
    $winner->complete('won');
    echo await_first_success($futures)[0], "\n";

    return [$futures[1], $loser];
}

[$future, $state] = race();
$state->error(new RuntimeException('nobody needs it'));
unset($future, $state);

echo "the race is lost\n";
$first = new FutureState();
$second = new FutureState();
$futures = [new Future($first), new Future($second)];
Async\spawn(static fn() => $first->error(new RuntimeException('first is down')));

try {
    Async\await_any_or_fail($futures);
} catch (RuntimeException $e) {
    echo $e->getMessage(), "\n";
}

$second->error(new RuntimeException('second is down'));
unset($futures, $first, $second);

echo "awaited again, in vain\n";
[$future, $state] = race();

try {
    await($future, timeout(1));
} catch (OperationCanceledException) {
}

$state->error(new RuntimeException('needed'));
unset($future, $state);
echo "end\n";

?>
--EXPECTF--
won
the race is lost
first is down
awaited again, in vain
won
end

Fatal error: Uncaught RuntimeException: needed in %s052-loser_of_a_race.php:49
Stack trace:
#0 {main}
  thrown in %s on line 49
