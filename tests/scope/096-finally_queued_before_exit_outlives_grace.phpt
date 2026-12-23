--TEST--
Scope: a finally() handler that outlives async.shutdown_grace is cancelled before it is terminated
--INI--
async.shutdown_grace=50
--FILE--
<?php

use Async\Scope;
use function Async\delay;

$scope = new Scope();
$scope->finally(static function (): void {
    try {
        delay(60000);
    } catch (Async\AsyncCancellation $cancellation) {
        echo $cancellation->getMessage(), "\n";
    } finally {
        echo "released\n";
    }
});
unset($scope);

exit("exit\n");
?>
--EXPECT--
exit
Graceful shutdown
released
