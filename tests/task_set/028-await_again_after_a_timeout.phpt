--TEST--
TaskSet: a task that failed between two await() calls on one Future is given once
--FILE--
<?php

use Async\OperationCanceledException;
use Async\TaskSet;
use function Async\await;
use function Async\delay;
use function Async\spawn;
use function Async\timeout;

await(spawn(static function (): void {
    foreach (['joinNext', 'joinAll'] as $method) {
        $set = new TaskSet();
        $set->spawn(static function (): void {
            delay(5);
            throw new RuntimeException('job 1 failed');
        });
        $next = $set->$method();

        try {
            await($next, timeout(1));
        } catch (OperationCanceledException) {
            echo "$method: not yet\n";
        }

        delay(10);

        try {
            await($next);
        } catch (Exception $e) {
            echo '  caught: ', $e::class, "\n";
        }

        echo '  left: ', count($set), "\n";
        $set->spawn(static fn() => 'job 2');
        echo '  ', implode((array) await($set->$method())), "\n";
    }
}));

/* Nobody comes back: the Future tells. */
await(spawn(static function (): void {
    $set = new TaskSet();
    $set->spawn(static function (): void {
        delay(5);
        throw new RuntimeException('job 3 failed');
    });
    $next = $set->joinNext();

    try {
        await($next, timeout(1));
    } catch (OperationCanceledException) {
    }

    delay(10);
}));

echo "end\n";

?>
--EXPECTF--
joinNext: not yet
  caught: RuntimeException
  left: 0
  job 2
joinAll: not yet
  caught: Async\CompositeException
  left: 0
  job 2

Warning: Unhandled exception in Future: job 3 failed; use catch() or ignore() to handle. Created at %s:%d in %s on line %d
end
