--TEST--
Scope: a service that a finally() handler started long before exit() is cancelled like any other
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;

$ready = false;
$scope = new Scope();
$scope->finally(static function () use (&$ready): void {
    spawn(static function () use (&$ready): void {
        delay(1);
        spawn(static function (): void {
            echo "must not run\n";
        });
        $ready = true;

        try {
            delay(60000);
        } finally {
            echo "the service ends\n";
        }
    });
});
unset($scope);

while (!$ready) {
    suspend();
}

exit("exit\n");
?>
--EXPECT--
exit
the service ends
