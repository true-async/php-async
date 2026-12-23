--TEST--
Scope: a finally() handler still queued when async.shutdown_grace ends runs, and gets the cancellation of the caller
--INI--
async.shutdown_grace=50
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;
use function Async\delay;
use function Async\graceful_shutdown;

$queued = new Scope();
$queued->finally(static function (): void {
    echo "queued\n";

    try {
        delay(60000);
    } catch (AsyncCancellation $cancellation) {
        echo $cancellation->getMessage(), "\n";
    }
});
$busy = new Scope();
$busy->finally(static function (): void {
    $end = hrtime(true) + 150_000_000;

    while (hrtime(true) < $end);

    echo "busy ends\n";
});
unset($queued, $busy);

graceful_shutdown(new AsyncCancellation('deploy'));
?>
--EXPECT--
busy ends
queued
deploy
