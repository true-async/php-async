--TEST--
Async\spawn_with: exit() in a hook of a strategy that dies with the call ends the script
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use Async\SpawnStrategy;
use function Async\spawn_with;

final class ExitInHook implements SpawnStrategy
{
    public function provideScope(): ?Scope
    {
        return new Scope();
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        return [];
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        exit("exit\n");
    }
}

spawn_with(new ExitInHook(), static function (): void {
    echo "must not run\n";
});
echo "must not run\n";
?>
--EXPECT--
exit
