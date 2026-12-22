--TEST--
Coroutine: an exception handler called for a coroutine cancelled before it started may shut the script down
--FILE--
<?php
/*
 * The destructor of the argument throws, and the scope's exception handler runs while the coroutine
 * is finalized. The shutdown must not take that coroutine for one still to be cancelled.
 */
use Async\Scope;
use function Async\delay;
use function Async\graceful_shutdown;

class Thrower
{
    public function __destruct()
    {
        throw new Exception('from the destructor');
    }
}

$scope = new Scope();
$scope->setExceptionHandler(static function (Scope $scope, Async\Coroutine $coroutine, Throwable $e) {
    echo "handler: {$e->getMessage()}\n";
    graceful_shutdown();
});
$scope->spawn(static fn (Thrower $argument) => 1, new Thrower())->cancel();

try {
    delay(1000);
} catch (Async\AsyncCancellation $e) {
    echo "main: {$e->getMessage()}\n";
}
?>
--EXPECT--
handler: from the destructor
main: Graceful shutdown
