--TEST--
Deadlock: an exception in a finally block does not take the place of the DeadlockError
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\spawn;

ini_set('async.debug_deadlock', false);
register_shutdown_function(static function (): void {
    echo "shutdown function\n";
});

spawn(static function (): void {
    try {
        await(new Future(new FutureState()));
    } finally {
        throw new LogicException('in finally');
    }
});
?>
--EXPECTF--
Fatal error: Uncaught Async\DeadlockError: Deadlock detected: no active coroutines, 1 coroutines in waiting in %s:%d
Stack trace:
%A
Next Async\AsyncCancellation: Deadlock detected in %s:%d
Stack trace:
%A
Next LogicException: in finally in %s:%d
Stack trace:
%A
  thrown in %s on line %d
shutdown function
