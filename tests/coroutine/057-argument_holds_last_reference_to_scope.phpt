--TEST--
Coroutine: cancelled before it started, it keeps its cancellation when its argument held the last reference to the scope
--FILE--
<?php
use Async\AsyncCancellation;
use Async\Coroutine;
use Async\Scope;
use function Async\delay;

function spawn_with_its_scope(): Coroutine
{
    $scope = new Scope();
    return $scope->spawn(static fn (Scope $scope) => 1, $scope);
}

$coroutine = spawn_with_its_scope();
$coroutine->cancel(new AsyncCancellation('mine'));
delay(5);
echo $coroutine->getException()->getMessage(), "\n";
?>
--EXPECT--
mine
