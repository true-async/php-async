--TEST--
Scope: an exception handler terminated after async.shutdown_grace is not called again
--INI--
async.shutdown_grace=50
--FILE--
<?php
/* The coroutine of the finally() handlers runs it. The exit token of the termination was taken for a failure of the
 * handler: the exception went on, and the end of the coroutine called the handler once more, which waited forever. */
use Async\AsyncCancellation;
use Async\Scope;
use function Async\delay;
use function Async\suspend;

$calls = 0;
$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, $coroutine, Throwable $e) use (&$calls): void {
    $calls++;
    echo "call $calls: ", $e->getMessage(), "\n";

    while ($calls === 1) {
        try {
            delay(60000);
        } catch (AsyncCancellation $cancellation) {
            echo $cancellation->getMessage(), "\n";
        }
    }
});
$scope->finally(static function (): void {
    delay(1);
    throw new RuntimeException('from finally()');
});
$scope->dispose();

while ($calls === 0) {
    suspend();
}

exit("exit\n");
?>
--EXPECTF--
call 1: from finally()
exit
Graceful shutdown

Warning: 1 coroutine(s) did not end within async.shutdown_grace after the shutdown cancellation and are terminated in %s on line %d
