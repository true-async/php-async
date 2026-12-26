--TEST--
Scope: an exception during the shutdown does not cut off the finally() handlers of other scopes
--FILE--
<?php

use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$failing = new Scope();
$failing->finally(static function (): void {
    echo "failing\n";
    throw new LogicException('from the handler');
});
$waiting = new Scope();
$waiting->finally(static function (): void {
    echo "waiting\n";
    echo await(spawn(static function (): string {
        delay(20);

        return 'waiting ends';
    })), "\n";
});
$last = new Scope();
$last->finally(static function (): void {
    echo "last\n";
});
unset($last, $waiting, $failing);

exit("exit\n");
?>
--EXPECTF--
exit
failing
waiting
last
waiting ends

Fatal error: Uncaught LogicException: from the handler in %s:%d
Stack trace:
#0 [internal function]: {closure:%s}(Object(Async\Scope))
#1 {main}
  thrown in %s on line %d
