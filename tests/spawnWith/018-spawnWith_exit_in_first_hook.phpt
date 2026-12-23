--TEST--
Async\spawn_with: exit() in beforeCoroutineEnqueue() ends the script, finally() handlers of the scope run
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
        $scope = new Scope();
        $scope->finally(static function (): void {
            echo "finally\n";
        });

        return $scope;
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        exit("exit\n");
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        echo "must not run\n";
    }
}

spawn_with(new ExitInHook(), static function (): void {
    echo "must not run\n";
});
echo "must not run\n";
?>
--EXPECT--
exit
finally
