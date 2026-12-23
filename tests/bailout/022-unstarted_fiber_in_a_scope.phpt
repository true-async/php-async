--TEST--
Fatal error with a Fiber that was not started in a Scope that outlives it
--FILE--
<?php

use Async\Scope;
use function Async\await;

$scope = new Scope();
$fiber = await($scope->spawn(static fn() => new Fiber(static fn() => null)));

(static function (): void {
    eval('function twice() {} function twice() {}');
})();
?>
--EXPECTF--
Fatal error: Cannot redeclare function twice()%A
