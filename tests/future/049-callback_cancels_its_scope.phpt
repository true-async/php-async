--TEST--
Future: a callback that cancels its own scope and fails; the callbacks behind it are called
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\suspend;

$scope = new Scope();
$state = new FutureState();
$last = await($scope->spawn(static function () use ($scope, $state): Future {
    return (new Future($state))
        ->map(static function () use ($scope): void {
            $scope->cancel();
            throw new RuntimeException('payment refused');
        })
        ->finally(static function (): void {
            echo "lock released\n";
        });
}));
$state->complete(1);

try {
    await($last);
} catch (RuntimeException $e) {
    echo $e->getMessage(), "\n";
}

?>
--EXPECT--
lock released
payment refused
