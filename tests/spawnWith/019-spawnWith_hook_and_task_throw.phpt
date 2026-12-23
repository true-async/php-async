--TEST--
Async\spawn_with: a hook throws after the task has failed: the caller gets the exception of the hook
--INI--
zend.exception_ignore_args=1
--FILE--
<?php

use Async\Coroutine;
use Async\Scope;
use Async\SpawnStrategy;
use function Async\delay;
use function Async\spawn_with;

final class ThrowsLate implements SpawnStrategy
{
    private Scope $scope;

    public function __construct()
    {
        $this->scope = new Scope();
    }

    public function provideScope(): ?Scope
    {
        return $this->scope;
    }

    public function beforeCoroutineEnqueue(Coroutine $coroutine, Scope $scope): array
    {
        return [];
    }

    public function afterCoroutineEnqueue(Coroutine $coroutine, Scope $scope): void
    {
        delay(5);
        throw new RuntimeException('from the hook');
    }
}

$strategy = new ThrowsLate();

try {
    spawn_with($strategy, static fn() => throw new LogicException('from the task'));
} catch (RuntimeException $exception) {
    echo $exception->getMessage(), "\n", $exception->getPrevious()->getMessage(), "\n";
}

echo "end\n";
?>
--EXPECT--
from the hook
from the task
end
