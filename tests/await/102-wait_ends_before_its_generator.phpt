--TEST--
await functions: the wait ends while the generator waits for its next item
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use Async\OperationCanceledException;
use function Async\await;
use function Async\await_all;
use function Async\await_all_or_fail;
use function Async\await_any_or_fail;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

function items(Future $first): Generator
{
    yield $first;
    yield (new Future(new FutureState()))->ignore();
    delay(10);
    echo "  the generator goes on\n";
    yield Future::completed('late')->ignore();
    echo "  never reached\n";
}

function never(): Future
{
    return new Future(new FutureState());
}

echo "error\n";
$state = new FutureState();
spawn(static function () use ($state): void {
    delay(1);
    $state->error(new RuntimeException('failed'));
});

try {
    await_all_or_fail(items(new Future($state)));
} catch (RuntimeException $e) {
    echo '  caught: ', $e->getMessage(), "\n";
}

delay(20);

echo "enough results\n";
$state = new FutureState();
spawn(static function () use ($state): void {
    delay(1);
    $state->complete('first');
});
$first = await_any_or_fail(items(new Future($state)));
echo "  $first\n";
delay(20);

echo "timeout\n";

try {
    await_all(items(never()), timeout(1));
} catch (OperationCanceledException) {
    echo "  timeout\n";
}

delay(20);

echo "cancel\n";
$coroutine = spawn(static fn() => await_all(items(never())));
delay(1);
$coroutine->cancel();

try {
    await($coroutine);
} catch (AsyncCancellation) {
    echo "  cancelled\n";
}

delay(20);

echo "exit\n";
spawn(static fn() => await_all(items(never())));
delay(1);
exit(0);

?>
--EXPECT--
error
  caught: failed
  the generator goes on
enough results
  first
  the generator goes on
timeout
  timeout
  the generator goes on
cancel
  cancelled
  the generator goes on
exit
