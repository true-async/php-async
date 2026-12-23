--TEST--
Scope: coroutines that start one another from a finally() handler do not keep exit() from ending the script
--INI--
async.shutdown_grace=50
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\spawn;

function link_without_wait(): void
{
    spawn(link_without_wait(...));
}

function link_from_finally(): void
{
    try {
        delay(60000);
    } finally {
        spawn(link_from_finally(...));
    }
}

$scope = new Scope();
$scope->finally(static function (): void {
    spawn(link_without_wait(...));
    spawn(link_from_finally(...));
});
unset($scope);

exit("exit\n");
?>
--EXPECTF--
exit

Warning: %d coroutine(s) did not end within async.shutdown_grace after the shutdown cancellation and are terminated in Unknown on line 0
