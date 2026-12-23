--TEST--
Async\spawn_with: a Scope that is already disposed is refused
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\spawn_with;

$scope = new Scope();
$scope->spawn(static fn() => null);
$scope->cancel();

while (false === $scope->isClosed()) {
    delay(1);
}

try {
    spawn_with($scope, static function (): void {
        echo "must not run\n";
    });
} catch (Async\AsyncException $exception) {
    echo $exception->getMessage(), "\n";
}

delay(1);
echo "end\n";
?>
--EXPECT--
Scope object has been disposed
end
