--TEST--
Scope: a finally() handler gets the scope object also when the script has dropped it before the handler runs
--FILE--
<?php

use Async\Scope;
use function Async\delay;

$scope = new Scope();
$scope->finally(static function (Scope $scope): void {
    delay(1);
    var_dump($scope->isClosed());
});
$scope->cancel();
unset($scope);
delay(5);
echo "end\n";
?>
--EXPECT--
bool(true)
end
