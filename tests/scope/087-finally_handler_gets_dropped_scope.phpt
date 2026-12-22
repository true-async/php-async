--TEST--
Scope: a finally() handler gets the scope object also when the script has dropped it before the handler runs
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\suspend;

$scope = new Scope();
$scope->finally(static function (Scope $scope): void {
    delay(1);
    var_dump($scope->isClosed());
});
$scope->cancel();
unset($scope);
delay(5);

// Closed only after its handlers, and not yet when the object goes.
$scope = new Scope();
$scope->finally(static function (Scope $scope): void {
    delay(5);
    var_dump($scope->isCancelled());
});
$scope->spawn(static function (): void {
    try {
        delay(5000);
    } finally {
        delay(1);
    }
});
suspend();
$scope->cancel();
$scope->cancel();
delay(3);
unset($scope);
delay(10);
echo "end\n";
?>
--EXPECT--
bool(true)
bool(true)
end
