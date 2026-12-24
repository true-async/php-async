--TEST--
Future: an error that nobody takes is reported once, by the last Future of the chain
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;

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
    $state = new FutureState();
    $tail = (new Future($state))->map(static fn($value) => $value)->map(static fn($value) => $value);
    $state->error(new RuntimeException('lost'));
    settle();
    unset($state);
    settle();
    echo "source dropped\n";
    unset($tail);
    settle();
    echo "tail dropped\n";
}));
echo "end\n";

?>
--EXPECT--
source dropped
scope: RuntimeException, lost
tail dropped
end
