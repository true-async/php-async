--TEST--
Scope: exit() in a helper function that held the last reference to the scope of the coroutine
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Scope;
use function Async\await;

function serve(ArrayObject $registry): void
{
    $scope = $registry[0];
    unset($registry[0]);

    exit("exit\n");
}

$registry = new ArrayObject([new Scope()]);
$coroutine = $registry[0]->spawn(static function () use ($registry): void {
    serve($registry);
});

try {
    await($coroutine);
} catch (AsyncCancellation $cancellation) {
    echo $cancellation->getMessage(), "\n";
}
?>
--EXPECT--
exit
Graceful shutdown
