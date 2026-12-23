--TEST--
Scope: finally() handlers queued just before an uncaught exception run
--FILE--
<?php

use Async\Scope;
use function Async\delay;

$scope = new Scope();
$scope->finally(static function (): void {
    echo "first\n";
    delay(20);
    echo "first ends\n";
});
$scope->finally(static function (): void {
    echo "second\n";
});
unset($scope);

throw new RuntimeException('uncaught');
?>
--EXPECTF--
first
second
first ends

Fatal error: Uncaught RuntimeException: uncaught in %s:%d
Stack trace:
#0 {main}
  thrown in %s on line %d
