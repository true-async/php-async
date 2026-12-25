--TEST--
Future: destructors of what a chain held may wait, and what they throw goes to the scope
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\delay;

class Lease
{
    public function __construct(private readonly bool $fails)
    {
    }

    public function __destruct()
    {
        delay(1);
        echo "released\n";

        if ($this->fails) {
            throw new RuntimeException('from the destructor');
        }
    }
}

$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e): void {
    echo 'handler: ', $e->getMessage(), "\n";
});

foreach ([false, true] as $fails) {
    $coroutine = $scope->spawn(static function () use ($fails): void {
        $state = new FutureState();
        $source = new Future($state);
        $last = $source->map(static fn() => new Lease($fails))->map(static fn() => 'used');
        $state->complete(1);
        echo await($last), "\n";
        delay(500);
        echo "source goes\n";
    });
    await($coroutine);
}

echo $scope->isCancelled() ? "cancelled\n" : "scope goes on\n";

?>
--EXPECT--
used
released
source goes
used
released
handler: from the destructor
source goes
scope goes on
