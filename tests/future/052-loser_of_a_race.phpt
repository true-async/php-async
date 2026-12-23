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
awaited again, in vain
won

Warning: Unhandled exception in Future: needed; %a
end
